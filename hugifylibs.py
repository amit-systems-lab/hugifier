# Copyright (c) 2024 Nadav Amit
#
# SPDX-License-Identifier: MIT
import argparse
import os
import subprocess
import shutil
import tempfile
import sys
import struct

verbose:bool = False

def get_dependencies(executable, visited=None):
    if visited is None:
        visited = set()

    print(f"Getting dependencies for {executable}")
    
    if executable in visited:
        return []
    
    visited.add(executable)
    
    try:
        result = subprocess.run(['ldd', executable], capture_output=True, text=True, check=True)
        dependencies = [line.split()[2] for line in result.stdout.splitlines() if '=>' in line and line.split()[2] != 'not']
        
        all_dependencies = [executable]
        for dep in dependencies:
            all_dependencies.extend(get_dependencies(dep, visited))
        
        return list(dict.fromkeys(all_dependencies))  # Remove duplicates while preserving order
    except subprocess.CalledProcessError:
        print(f"Error: Unable to get dependencies for {executable}")
        return []

def get_segment_size(file_path):
    try:
        result = subprocess.run(['readelf', '-l', file_path], capture_output=True, text=True, check=True)
        lines = result.stdout.splitlines()
        for i, line in enumerate(lines):
            if i == len(lines) - 1:
                break
            if 'LOAD' in line and 'R E' in lines[i + 1]:
                size_line = lines[i + 1].strip().split()
                if len(size_line) >= 2:
                    size = int(size_line[1], 16)
                    return size // (1024)  # Convert to KB
        print(f"Warning: No suitable LOAD segment found for {file_path}")
        return 0
    except subprocess.CalledProcessError:
        print(f"Error: Unable to get segment size for {file_path}")
        return 0

def get_build_id(file_path):
    try:
        result = subprocess.run(['readelf', '-n', file_path], capture_output=True, text=True, check=True)
        for line in result.stdout.splitlines():
            if 'Build ID:' in line:
                return line.split(':')[1].strip()
        return None
    except subprocess.CalledProcessError:
        print(f"Error: Unable to get Build ID for {file_path}")
        return None

def get_ubuntu_debug_package(file_path):
    """Try to find the debug package for a given file using Ubuntu's debug symbol tools."""
    try:
        # Check if we have the 'find-dbgsym-packages' tool from debian-goodies
        if shutil.which('find-dbgsym-packages'):
            result = subprocess.run(['find-dbgsym-packages', file_path], 
                                    capture_output=True, text=True, check=False)
            if result.returncode == 0 and result.stdout.strip():
                package_name = result.stdout.strip().split()[0]
                print(f"Found debug package: {package_name}")
                return package_name
        
        # Another option: try using apt-file to find the debug package
        if shutil.which('apt-file'):
            basename = os.path.basename(file_path)
            result = subprocess.run(['apt-file', 'search', f"{basename}.debug"], 
                                    capture_output=True, text=True, check=False)
            if result.returncode == 0 and result.stdout.strip():
                for line in result.stdout.splitlines():
                    if '-dbgsym' in line or '-dbg' in line:
                        package_name = line.split(':')[0]
                        print(f"Found debug package via apt-file: {package_name}")
                        return package_name
    except Exception as e:
        print(f"Error searching for debug package: {e}")
    
    return None

def find_debug_file(file_path):
    """Find the debug file for the given executable using multiple methods."""
    debug_file = None
    
    # Method 0: Use debuginfod-find (GDB's method)
    if shutil.which('debuginfod-find'):
        try:
            result = subprocess.run(['debuginfod-find', 'debuginfo', file_path], 
                                    capture_output=True, text=True, check=False)
            if result.returncode == 0 and result.stdout.strip():
                debug_path = result.stdout.strip()
                if os.path.exists(debug_path):
                    print(f"Found debug file via debuginfod-find: {debug_path}")
                    return debug_path
        except Exception as e:
            print(f"Error using debuginfod-find: {e}")
    
    # Method 1: Use build ID
    build_id = get_build_id(file_path)
    if build_id:
        debug_path = f"/usr/lib/debug/.build-id/{build_id[:2]}/{build_id[2:]}.debug"
        if os.path.exists(debug_path):
            print(f"Found debug file via build ID: {debug_path}")
            return debug_path
    
    # Method 2: Check direct debug file path
    basename = os.path.basename(file_path)
    direct_debug_path = f"/usr/lib/debug{file_path}.debug"
    if os.path.exists(direct_debug_path):
        print(f"Found direct debug file: {direct_debug_path}")
        return direct_debug_path
    
    # Method 3: Check if debug file is in the same directory (with .debug extension)
    same_dir_debug = f"{file_path}.debug"
    if os.path.exists(same_dir_debug):
        print(f"Found debug file in same directory: {same_dir_debug}")
        return same_dir_debug
    
    print(f"No debug file found for {file_path}")
    return None

def copy_permissions(src_path, dst_path):
    """Copy the permissions from source file to destination file."""
    st = os.stat(src_path)
    os.chmod(dst_path, st.st_mode)

def is_pic_elf(file_path):
    """Return True if ELF file is ET_DYN (PIC/PIE), else False."""
    try:
        with open(file_path, 'rb') as f:
            hdr = f.read(18)
        assert len(hdr) >= 18 and hdr[:4] == b'\x7fELF', f"Not a valid ELF: {file_path}"
        assert hdr[5] == 1, f"Big-endian ELF not supported: {file_path}"  # EI_DATA == ELFDATA2LSB
        # e_type is a 2-byte value at offset 16; ET_DYN == 3
        return struct.unpack_from('<H', hdr, 16)[0] == 3
    except Exception:
        return False

def process_file(file_path, output_dir, size_threshold, processor, debug, temp_dir=None):
    global verbose
    output_path = os.path.join(output_dir, os.path.basename(file_path))
    if os.path.exists(output_path):
        print(f"Skipping {file_path} : already processed")
        return None

    # --- PIC/PIE check ---
    if not is_pic_elf(file_path):
        print(f"Skipping {file_path} : not PIC/PIE (ET_DYN)")
        return None

    size = get_segment_size(file_path)
    if size < size_threshold:
        print(f"Skipping {file_path} : size below threshold ({size} KB)")
        return None

    try:
        input_file = file_path
        temp_file_created = False
        
        if debug:
            debug_file = find_debug_file(file_path)
            
            if debug_file:
                if temp_dir:
                    # Use the specified temp directory
                    os.makedirs(temp_dir, exist_ok=True)
                    basename = os.path.basename(file_path)
                    combined_file = os.path.join(temp_dir, f"{basename}")
                    subprocess.run(['eu-unstrip', file_path, debug_file, '-o', combined_file], check=True)
                    input_file = combined_file
                    temp_file_created = True
                else:
                    # Use a temporary file that will be deleted later
                    with tempfile.NamedTemporaryFile(prefix="debug_", suffix=".tmp", delete=False) as tmp_file:
                        subprocess.run(['eu-unstrip', file_path, debug_file, '-o', tmp_file.name], check=True)
                        input_file = tmp_file.name
                        temp_file_created = True
                
                # Copy original file permissions to the combined file
                copy_permissions(file_path, input_file)
            else:
                # Suggest installing debug packages if on Ubuntu/Debian
                if shutil.which('apt'):
                    print(f"Debug symbols not found. You could try:")
                    print(f"  1. Installing debuginfod: sudo apt install debuginfod")
                    print(f"  2. Setting up debuginfod environment: export DEBUGINFOD_URLS=\"https://debuginfod.ubuntu.com\"")
                    
                    pkg = get_ubuntu_debug_package(file_path)
                    if pkg:
                        print(f"  3. Or manually install: sudo apt install {pkg}")
                    else:
                        print(f"  3. Or manually install: sudo apt install <package>-dbgsym")
                        print(f"     (Enable dbgsym repositories: sudo apt install ubuntu-dbgsym-keyring)")
        
        # Process the file
        result = subprocess.run([processor, input_file, output_path], 
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if verbose:
            print(result.stdout)
            print(result.stderr)
        result.check_returncode()
        
        # Copy original file permissions to the output file
        copy_permissions(file_path, output_path)
        
        # If temp_dir is not specified and we created a temporary file, delete it
        if temp_file_created and not temp_dir and input_file != file_path:
            os.unlink(input_file)
            
        if temp_dir and temp_file_created:
            print(f"Combined file kept at: {input_file}")
        
        print(f"Processed {file_path} -> {output_path}")
        return True
    except subprocess.CalledProcessError as e:
        print(f"Error: Processing failed for {file_path}: {e}")
        return False
    except OSError as e:
        print(f"Error: Permission operation failed for {file_path}: {e}")
        return False
    finally:
        # Only clean up temp files if we're not keeping them and a temp file was created
        if not temp_dir and temp_file_created and input_file != file_path:
            try:
                os.unlink(input_file)
            except OSError:
                pass

def check_required_tools():
    missing_tools = []

    # Check for eu-unstrip
    if not shutil.which('eu-unstrip'):
        missing_tools.append('eu-unstrip')

    # Check for ldd
    if not shutil.which('ldd'):
        missing_tools.append('ldd')

    # Check for readelf
    if not shutil.which('readelf'):
        missing_tools.append('readelf')

    if missing_tools:
        print("Error: The following required tools are not installed:")
        for tool in missing_tools:
            print(f"- {tool}")
        
        print("\nPlease install the missing tools and try again.")
        
        if 'eu-unstrip' in missing_tools:
            print("\nTo install eu-unstrip:")
            print("- On Ubuntu/Debian: sudo apt-get install elfutils")
            print("- On Fedora/CentOS: sudo dnf install elfutils")
            print("- On Arch Linux: sudo pacman -S elfutils")
        
        if 'ldd' in missing_tools:
            print("\nTo install ldd:")
            print("- On most Linux systems, ldd is part of the glibc package and should be installed by default.")
            print("- If it's missing, try updating your system: sudo apt update && sudo apt upgrade (for Ubuntu/Debian)")

        if 'readelf' in missing_tools:
            print("\nTo install readelf:")
            print("- On Ubuntu/Debian: sudo apt-get install binutils")
            print("- On Fedora/CentOS: sudo dnf install binutils")
            print("- On Arch Linux: sudo pacman -S binutils")
        
        sys.exit(1)

    # Optional tools
    optional_tools = []
    if not shutil.which('find-dbgsym-packages'):
        optional_tools.append('find-dbgsym-packages')
    
    if not shutil.which('debuginfod-find'):
        optional_tools.append('debuginfod-find')
    
    if optional_tools:
        print("\nThe following optional tools are not installed:")
        for tool in optional_tools:
            print(f"- {tool}")
        
        if 'find-dbgsym-packages' in optional_tools:
            print("\nTo install find-dbgsym-packages (improves debug symbol finding):")
            print("- On Ubuntu/Debian: sudo apt-get install debian-goodies")
            
        if 'debuginfod-find' in optional_tools:
            print("\nTo install debuginfod-find (GDB's debug symbol finder):")
            print("- On Ubuntu/Debian: sudo apt-get install debuginfod")
            print("- You may also need to enable the debuginfod client:")
            print("  export DEBUGINFOD_URLS=\"https://debuginfod.ubuntu.com\"")

    print("All required tools are installed.")

def main():
    global verbose
    parser = argparse.ArgumentParser(description="Process executable and its dependencies.")
    parser.add_argument("executable", help="Path to the executable")
    parser.add_argument("--output-dir", default="output", help="Output directory")
    parser.add_argument("--size-threshold", type=int, default=4, help="Size threshold in KB")
    parser.add_argument("--processor", default="bin/hugifier", help="Path to the hugifier")
    parser.add_argument("--debug", action="store_true", help="Use debug symbols if available")
    parser.add_argument("--verbose", action="store_true", help="Enable verbose output")
    parser.add_argument("--temp-dir", help="Directory to keep combined files (after eu-unstrip)")
    args = parser.parse_args()

    if args.verbose:
        verbose = True

    if not os.path.exists(args.output_dir):
        os.makedirs(args.output_dir)

    # Check if DEBUGINFOD_URLS environment variable is set
    if not os.environ.get('DEBUGINFOD_URLS') and shutil.which('debuginfod-find'):
        print("Notice: DEBUGINFOD_URLS environment variable is not set.")
        print("For better debug symbol finding, you may want to set:")
        print("  export DEBUGINFOD_URLS=\"https://debuginfod.ubuntu.com\"")
        print("  (or add to your .bashrc for persistent configuration)")
        print()
        
    check_required_tools()
    
    dependencies = get_dependencies(args.executable)
    
    succeeded = 0
    failed = 0
    skipped = 0

    for dep in dependencies:
        result = process_file(dep, args.output_dir, args.size_threshold, args.processor, args.debug, args.temp_dir)
        if result is True:
            succeeded += 1
        elif result is False:
            failed += 1
        else:
            skipped += 1

    print(f"Processing complete. Succeeded: {succeeded}, Failed: {failed}, Skipped: {skipped}")

if __name__ == "__main__":
    main()

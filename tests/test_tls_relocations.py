#!/usr/bin/env python3
import subprocess
import sys
import re

def run_command(cmd):
    """Run command and return output"""
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"Command {cmd} failed: {result.stderr}")
    return result.stdout

def get_tls_relocations(binary):
    """Extract TLS relocations from binary"""
    output = run_command(['readelf', '-r', binary])
    tls_relocs = []
    
    for line in output.splitlines():
        # Look for TLS relocations
        if 'R_AARCH64_TLS' in line or 'R_X86_64_TLS' in line:
            tls_relocs.append(line.strip())
    
    return tls_relocs

def parse_relocation_line(line):
    """Parse a relocation line to extract offset, type, and symbol info"""
    # Example: "00000020ff18  05c600000406 R_AARCH64_TLS_TPR 0000000000060040 exported_tls_int + 0"
    parts = line.split()
    if len(parts) >= 4:
        offset = parts[0]
        reloc_type = parts[2]
        symbol_value = parts[3] if len(parts) > 3 else None
        symbol_name = parts[4] if len(parts) > 4 else None
        return {
            'offset': offset,
            'type': reloc_type,
            'symbol_value': symbol_value,
            'symbol_name': symbol_name
        }
    return None

def main():
    print("Testing TLS relocation preservation...")
    
    # Build the binaries first
    print("Building hugifier...")
    run_command(['make', '-C', '..'])
    
    # Compile library
    print("\nCompiling TLS library...")
    run_command(['gcc', '-g', '-fPIC', '-shared', 'test_tls_relocs_lib.c', '-o', 'libtls_relocs.so'])
    
    # Compile main program
    print("Compiling main program...")
    run_command(['gcc', '-g', '-pthread', 'test_tls_relocs_main.c', '-L.', '-ltls_relocs', '-Wl,-rpath,.', '-o', 'test_tls_relocs.exe'])
    
    # Get original TLS relocations
    print("\nOriginal TLS relocations:")
    orig_relocs = get_tls_relocations('test_tls_relocs.exe')
    for reloc in orig_relocs:
        print(f"  {reloc}")
        parsed = parse_relocation_line(reloc)
        if parsed and parsed['symbol_value']:
            print(f"    Symbol value: {parsed['symbol_value']}")
    
    if not orig_relocs:
        print("  WARNING: No TLS relocations found in original binary!")
        print("  Checking library for TLS symbols...")
        lib_symbols = run_command(['readelf', '-s', 'libtls_relocs.so'])
        for line in lib_symbols.splitlines():
            if 'exported_tls' in line and 'TLS' in line:
                print(f"    {line.strip()}")
    
    # Run hugifier on both library and executable
    print("\nRunning hugifier on library...")
    run_command(['../bin/hugifier', 'libtls_relocs.so', 'libtls_relocs_huge.so'])
    
    print("Running hugifier on executable...")
    run_command(['../bin/hugifier', 'test_tls_relocs.exe', 'test_tls_relocs_huge.exe'])
    
    # Get modified TLS relocations
    print("\nModified TLS relocations:")
    mod_relocs = get_tls_relocations('test_tls_relocs_huge.exe')
    for reloc in mod_relocs:
        print(f"  {reloc}")
        parsed = parse_relocation_line(reloc)
        if parsed and parsed['symbol_value']:
            print(f"    Symbol value: {parsed['symbol_value']}")
    
    # Compare symbol values in relocations
    print("\nVerifying TLS relocations...")
    failed = False
    
    orig_parsed = [parse_relocation_line(r) for r in orig_relocs]
    mod_parsed = [parse_relocation_line(r) for r in mod_relocs]
    
    # Create dictionaries keyed by symbol name
    orig_by_name = {p['symbol_name']: p for p in orig_parsed if p and p['symbol_name']}
    mod_by_name = {p['symbol_name']: p for p in mod_parsed if p and p['symbol_name']}
    
    for name, orig in orig_by_name.items():
        if name in mod_by_name:
            mod = mod_by_name[name]
            if orig['symbol_value'] != mod['symbol_value']:
                print(f"ERROR: {name} symbol value changed from {orig['symbol_value']} to {mod['symbol_value']}")
                failed = True
            else:
                print(f"OK: {name} symbol value preserved at {orig['symbol_value']}")
        else:
            print(f"ERROR: {name} relocation missing in modified binary")
            failed = True
    
    # Test execution
    print("\nTesting execution...")
    print("Original executable output:")
    orig_output = run_command(['./test_tls_relocs.exe'])
    print(orig_output[:200] + "..." if len(orig_output) > 200 else orig_output)
    
    print("\nModified executable output:")
    run_command(['chmod', '+x', 'test_tls_relocs_huge.exe'])
    mod_output = run_command(['./test_tls_relocs_huge.exe'])
    print(mod_output[:200] + "..." if len(mod_output) > 200 else mod_output)
    
    if failed:
        print("\nTLS relocation test FAILED!")
        return 1
    else:
        print("\nTLS relocation test PASSED!")
        return 0

if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as e:
        print(f"Test failed: {e}", file=sys.stderr)
        sys.exit(1)
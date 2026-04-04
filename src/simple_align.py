#!/usr/bin/env python3
import sys
import os
import argparse
import struct
from elftools.elf.elffile import ELFFile

def modify_elf_alignment(input_file, output_file, pad_last_segment=False):
    try:
        # Get the original file permissions
        original_permissions = os.stat(input_file).st_mode & 0o777
        
        # Open the input ELF file for reading
        with open(input_file, 'rb') as f:
            # Read the entire file content
            elf_data = bytearray(f.read())
            
            # Reset the file pointer to the beginning
            f.seek(0)
            
            # Parse the ELF file
            try:
                elffile = ELFFile(f)
            except Exception as e:
                print(f"Error: Not a valid ELF file: {e}")
                return
            
            # Check if file is smaller than 2MB
            huge_page_size = 2 * 1024 * 1024
            file_size = len(elf_data)

            if file_size < huge_page_size:
                # Check if padding would help - find last PT_LOAD segment
                can_benefit_from_padding = False
                last_load_segment = None
                if pad_last_segment:
                    for segment in elffile.iter_segments():
                        if segment['p_type'] == 'PT_LOAD':
                            last_load_segment = segment
                    if last_load_segment:
                        seg_start = last_load_segment['p_vaddr']
                        file_end = seg_start + last_load_segment['p_filesz']
                        mem_end = seg_start + last_load_segment['p_memsz']
                        file_end_page = file_end // huge_page_size
                        mem_end_page = mem_end // huge_page_size
                        can_benefit_from_padding = file_end_page != mem_end_page

                if not can_benefit_from_padding:
                    print(f"Warning: Source file is smaller than 2MB ({file_size} bytes) and no padding is applicable.")
                    print(f"Copying file unchanged to {output_file}")
                    try:
                        with open(output_file, 'wb') as out:
                            out.write(elf_data)
                        os.chmod(output_file, original_permissions)
                        print(f"Preserved original file permissions: {oct(original_permissions)}")
                    except Exception as e:
                        print(f"Error: Failed to write output file: {e}")
                    return

            # Find the first loadable segment
            segment_found = False
            for segment_idx, segment in enumerate(elffile.iter_segments()):
                if segment['p_type'] == 'PT_LOAD':
                    # We found the first loadable segment
                    print(f"Found first PT_LOAD segment at index {segment_idx}")
                    print(f"Current alignment: {segment['p_align']}")
                    
                    # Calculate the offset in the file where the p_align field is located
                    segment_header_offset = elffile.header['e_phoff'] + segment_idx * elffile.header['e_phentsize']
                    
                    # The p_align field is at a specific offset in the program header
                    if elffile.elfclass == 32:  # 32-bit ELF
                        p_align_offset = segment_header_offset + 28  # p_align is at offset 28 in 32-bit ELF
                    else:  # 64-bit ELF
                        p_align_offset = segment_header_offset + 48  # p_align is at offset 48 in 64-bit ELF
                    
                    # Set the new alignment value (2MB = 2 * 1024 * 1024 = 2097152)
                    new_alignment = 2 * 1024 * 1024
                    
                    # Determine the endianness of the file
                    endian = '<' if elffile.little_endian else '>'
                    
                    # Write the new alignment value to the ELF data
                    try:
                        if elffile.elfclass == 32:  # 32-bit ELF
                            struct_format = f'{endian}I'  # Unsigned 32-bit integer
                            packed_value = struct.pack(struct_format, new_alignment)
                            elf_data[p_align_offset:p_align_offset + 4] = packed_value
                        else:  # 64-bit ELF
                            struct_format = f'{endian}Q'  # Unsigned 64-bit integer
                            packed_value = struct.pack(struct_format, new_alignment)
                            elf_data[p_align_offset:p_align_offset + 8] = packed_value
                    except struct.error as e:
                        print(f"Error: Failed to pack alignment value: {e}")
                        return
                    except IndexError as e:
                        print(f"Error: Failed to write alignment value (file offset out of range): {e}")
                        return
                    
                    segment_found = True
                    # Break the loop after finding the first loadable segment
                    break
            
            if not segment_found:
                print("Error: No loadable segment found in the ELF file")
                return
            
            # Now handle the last loadable segment if pad_last_segment is True
            if pad_last_segment:
                # Find the last loadable segment
                last_load_segment = None
                last_segment_idx = -1
                
                for segment_idx, segment in enumerate(elffile.iter_segments()):
                    if segment['p_type'] == 'PT_LOAD':
                        last_load_segment = segment
                        last_segment_idx = segment_idx
                
                if last_load_segment:
                    print(f"Found last PT_LOAD segment at index {last_segment_idx}")
                    
                    seg_start = last_load_segment['p_vaddr']
                    file_end = seg_start + last_load_segment['p_filesz']
                    mem_end = seg_start + last_load_segment['p_memsz']
                    
                    # Check if it crosses 2MB boundary. If it does, it means that part of the segment
                    # would be mapped as anonymous memory, so we would benefit from padding it, allowing
                    # the kernel to use huge pages.
                    huge_page_size = 2 * 1024 * 1024
                    file_end_page = file_end // huge_page_size
                    mem_end_page = mem_end // huge_page_size
                    
                    crosses_boundary = file_end_page != mem_end_page
                    
                    if crosses_boundary:
                        print(f"Last segment needs padding:")
                        print(f"  Crosses 2MB boundary: {crosses_boundary}")
                        print(f"  Current memory size: {last_load_segment['p_memsz']}")
                        
                        # Calculate new memsz to end on a 2MB boundary
                        new_mem_end = ((mem_end + huge_page_size - 1) // huge_page_size) * huge_page_size
                        new_memsz = new_mem_end - seg_start
                        
                        print(f"  New memory size: {new_memsz}")
                        
                        # Calculate the offset in the file where the p_memsz field is located
                        segment_header_offset = elffile.header['e_phoff'] + last_segment_idx * elffile.header['e_phentsize']
                        
                        # The p_memsz field is at a specific offset in the program header
                        if elffile.elfclass == 32:  # 32-bit ELF
                            p_memsz_offset = segment_header_offset + 20  # p_memsz is at offset 20 in 32-bit ELF
                        else:  # 64-bit ELF
                            p_memsz_offset = segment_header_offset + 40  # p_memsz is at offset 40 in 64-bit ELF
                        
                        # Determine the endianness of the file
                        endian = '<' if elffile.little_endian else '>'
                        
                        # Write the new memsz value to the ELF data
                        try:
                            if elffile.elfclass == 32:  # 32-bit ELF
                                struct_format = f'{endian}I'  # Unsigned 32-bit integer
                                packed_value = struct.pack(struct_format, new_memsz)
                                elf_data[p_memsz_offset:p_memsz_offset + 4] = packed_value
                            else:  # 64-bit ELF
                                struct_format = f'{endian}Q'  # Unsigned 64-bit integer
                                packed_value = struct.pack(struct_format, new_memsz)
                                elf_data[p_memsz_offset:p_memsz_offset + 8] = packed_value
                        except struct.error as e:
                            print(f"Error: Failed to pack memsz value: {e}")
                        except IndexError as e:
                            print(f"Error: Failed to write memsz value (file offset out of range): {e}")
                    else:
                        print("Last loadable segment doesn't need padding (it doesn't cross a 2MB boundary)")
            
            # Write the modified ELF data to the output file
            try:
                with open(output_file, 'wb') as out:
                    out.write(elf_data)
                
                # Apply the original permissions to the new file
                os.chmod(output_file, original_permissions)
                
                print(f"Modified ELF file and saved to {output_file}")
                print(f"Preserved original file permissions: {oct(original_permissions)}")
            except Exception as e:
                print(f"Error: Failed to write output file: {e}")
                
    except FileNotFoundError:
        print(f"Error: Input file not found: {input_file}")
    except Exception as e:
        print(f"Error: An unexpected error occurred: {e}")

def main():
    parser = argparse.ArgumentParser(description='Modify the alignment of the first loadable segment in an ELF file.')
    parser.add_argument('input_file', help='Input ELF file')
    parser.add_argument('--output', '-o', help='Output file (default: input_file_aligned)')
    parser.add_argument('--pad-last-segment', action='store_true', 
                        help='Pad the last loadable segment to end on a 2MB boundary if it is non-writable or crosses a 2MB boundary')
    
    args = parser.parse_args()
    
    # Determine output filename
    if args.output:
        output_file = args.output
    else:
        # Add suffix to input filename
        basename, ext = os.path.splitext(args.input_file)
        output_file = f"{basename}_aligned{ext}"
    
    modify_elf_alignment(args.input_file, output_file, args.pad_last_segment)

if __name__ == '__main__':
    main()

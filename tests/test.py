#!/usr/bin/env python3
import subprocess
import sys
import re
import os

def run_command(cmd):
    """Run command and return output, raise exception on failure"""
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"Command {cmd} failed: {result.stderr}")
    return result.stdout

def parse_load_segments(filename):
    """Parse LOAD program-header entries from readelf -lW output.
    Returns a list of dicts with offset/vaddr/filesz/memsz/flags."""
    output = run_command(['readelf', '-lW', filename])
    loads = []
    for line in output.splitlines():
        s = line.strip()
        if not s.startswith('LOAD'):
            continue
        parts = s.split()
        # Format with R+E (flags split): LOAD off vaddr paddr filesz memsz R E align
        # Format with R/RW/RWE:          LOAD off vaddr paddr filesz memsz Flg align
        if len(parts) == 9:
            flags = parts[6] + parts[7]
        else:
            flags = parts[6]
        loads.append({
            'offset': int(parts[1], 16),
            'vaddr':  int(parts[2], 16),
            'filesz': int(parts[4], 16),
            'memsz':  int(parts[5], 16),
            'flags':  flags,
        })
    return loads


def check_offset_vaddr_mod_2mb_match(filename, huge=0x200000):
    """Verify that for the executable LOAD, p_offset and p_vaddr have the
    same residue modulo 2MB. Without this property the kernel cannot place
    the segment on a 2MB-aligned VMA backed by the file (THP / file-backed
    huge pages need both vaddr and file offset 2MB-aligned in lockstep).
    Linkers normally produce binaries where this isn't true (e.g. lld
    leaves a 0x1000 vaddr/offset gap on the executable LOAD), so hugifier's
    transformation must establish it."""
    loads = parse_load_segments(filename)
    exec_load = next((l for l in loads if 'E' in l['flags']), None)
    if not exec_load:
        raise RuntimeError(f"{filename}: no executable LOAD")
    o_mod = exec_load['offset'] % huge
    v_mod = exec_load['vaddr']  % huge
    if o_mod != v_mod:
        raise RuntimeError(
            f"{filename}: exec LOAD p_offset%2MB=0x{o_mod:x} != p_vaddr%2MB=0x{v_mod:x} "
            f"(p_offset=0x{exec_load['offset']:x}, p_vaddr=0x{exec_load['vaddr']:x}). "
            f"Kernel can't place on a 2MB-aligned file-backed VMA.")
    print(f"offset%2MB == vaddr%2MB OK in {filename} "
          f"(both 0x{v_mod:x}; p_offset=0x{exec_load['offset']:x}, "
          f"p_vaddr=0x{exec_load['vaddr']:x})")


def check_re_chunk_isolation(filename, huge=0x200000):
    """Verify that every 2MB chunk *fully covered* by LOAD RE is not
    touched by any other LOAD's vaddr range. The fully-covered chunks
    are the ones the kernel can promote to a code huge page; partial
    chunks at the start/end of LOAD RE can legitimately share their
    range with the adjacent LOAD R / LOAD RW (e.g. lld-style binaries
    place the first partial RE chunk inside seg0's vaddr range, which
    is fine because a partial chunk is never huge-page eligible)."""
    loads = parse_load_segments(filename)
    exec_load = next((l for l in loads if 'E' in l['flags']), None)
    if not exec_load:
        raise RuntimeError(f"{filename}: no executable LOAD")

    re_lo = exec_load['vaddr']
    re_hi = re_lo + exec_load['memsz']
    full_lo = (re_lo + huge - 1) & ~(huge - 1)  # first fully-covered chunk start
    full_hi = re_hi & ~(huge - 1)               # one-past last fully-covered chunk start

    if full_hi <= full_lo:
        print(f"RE chunk isolation: no fully-covered 2MB chunks in {filename} "
              f"(RE [0x{re_lo:x}, 0x{re_hi:x}); too small)")
        return

    for l in loads:
        if l is exec_load:
            continue
        l_lo = l['vaddr']
        l_hi = l_lo + l['memsz']
        if l_lo < full_hi and l_hi > full_lo:
            raise RuntimeError(
                f"{filename}: LOAD vaddr 0x{l_lo:x}-0x{l_hi:x} (flags '{l['flags']}') "
                f"intersects a fully-covered RE 2MB chunk in [0x{full_lo:x}, 0x{full_hi:x}). "
                f"RE [0x{re_lo:x}, 0x{re_hi:x}); mmap-order will mix protections in shared chunks "
                f"and the kernel can't grant code huge pages.")
    print(f"RE chunk isolation OK in {filename} "
          f"(RE [0x{re_lo:x}, 0x{re_hi:x}), full chunks [0x{full_lo:x}, 0x{full_hi:x}) clear)")


def check_exec_load_end_aligned(filename, huge=0x200000):
    """Verify that for the executable LOAD, p_vaddr + p_memsz lands on a
    2MB boundary AND p_align is 2MB. The END being aligned is what makes
    the last code huge page eligible — it's required regardless of
    whether the START is also 2MB-aligned. (lld-style transformed
    binaries have a non-aligned p_vaddr clamped to seg0_end_after_shift,
    but the end is still extended to a 2MB boundary.)"""
    loads = parse_load_segments(filename)
    exec_load = next((l for l in loads if 'E' in l['flags']), None)
    if not exec_load:
        raise RuntimeError(f"{filename}: no executable LOAD")
    end = exec_load['vaddr'] + exec_load['memsz']
    if end % huge != 0:
        raise RuntimeError(
            f"{filename}: exec LOAD end 0x{end:x} (vaddr=0x{exec_load['vaddr']:x} + "
            f"memsz=0x{exec_load['memsz']:x}) is not 2MB-aligned")
    print(f"exec LOAD end 2MB-aligned OK in {filename} "
          f"(end=0x{end:x}, vaddr=0x{exec_load['vaddr']:x}, memsz=0x{exec_load['memsz']:x})")


def check_segment_alignment(filename):
    """Check if executable segment is properly 2MB aligned"""
    ALIGN_SIZE = 0x200000  # 2MB
    output = run_command(['readelf', '-Wl', filename])

    # Parse readelf output looking for LOAD segments with execute permission
    lines = output.splitlines()
    i = 0
    while i < len(lines):
        line = lines[i]
        if 'LOAD' in line:
            # Check if this line has flags (ARM64 format) or next line has flags (x86_64 format)
            has_exec = False
            flags_line = line

            # Check current line for flags
            if ' R E ' in line or ' RWE ' in line:
                has_exec = True
                flags_line = line
            # Check next line for flags (x86_64 format)
            elif i + 1 < len(lines) and (' R E ' in lines[i + 1] or ' RWE ' in lines[i + 1]):
                has_exec = True
                flags_line = lines[i + 1]

            if has_exec:
                # Parse LOAD segment values
                load_match = re.search(r'LOAD\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)', line)
                if not load_match:
                    raise RuntimeError(f"Failed to parse LOAD segment in {filename}")

                offset = int(load_match.group(1), 16)
                vaddr = int(load_match.group(2), 16)

                # Parse alignment - could be on same line or flags line
                align_match = re.search(r'0x([0-9a-f]+)\s*$', flags_line)
                if not align_match:
                    align_match = re.search(r'0x([0-9a-f]+)\s*$', line)

                if not align_match:
                    print(f"Line: {line}")
                    print(f"Flags line: {flags_line}")
                    raise RuntimeError(f"Failed to parse alignment in {filename}")

                align = int(align_match.group(1), 16)

                if align != ALIGN_SIZE:
                    raise RuntimeError(f"Alignment not 2MB in {filename}. Found: {align:#x}")
                if offset % ALIGN_SIZE != 0:
                    raise RuntimeError(f"Offset not 2MB aligned in {filename}. Found: {offset:#x}")
                if vaddr % ALIGN_SIZE != 0:
                    raise RuntimeError(f"Virtual address not 2MB aligned in {filename}. Found: {vaddr:#x}")
                print(f"Segment alignment OK in {filename}")
                return True
        i += 1

    raise RuntimeError(f"No executable segment found in {filename}")

def test_basic():
    """Test basic functionality"""
    print("\n=== Testing basic functionality ===")
    
    # Compile test program
    print("Compiling test program...")
    run_command(['gcc', '-g', '-fPIC', '-shared', 'test1.c', '-o', 'libtest1.so'])
    run_command(['gcc', '-g', '-pie', 'test1.c', '-o', 'test1.exe'])

    # Run original program
    print("Running original program...")
    original_output = run_command(['./test1.exe'])
    print(f"Original output: {original_output.strip()}")

    # Run hugifier
    print("Running hugifier...")
    run_command(['../bin/hugifier', 'libtest1.so', 'libtest1_huge.so'])
    run_command(['../bin/hugifier', 'test1.exe', 'test1_huge.exe'])

    # Make files executable
    os.chmod('test1_huge.exe', 0o755)
    os.chmod('libtest1_huge.so', 0o755)

    # Run modified program
    print("Running modified program...")
    modified_output = run_command(['./test1_huge.exe'])
    print(f"Modified output: {modified_output.strip()}")

    # Compare outputs
    if original_output != modified_output:
        raise RuntimeError("Output mismatch!")

    # Check segment alignments
    check_segment_alignment('test1_huge.exe')
    check_segment_alignment('libtest1_huge.so')

    # Regression: the 2MB chunk where RE ends must not be intersected by
    # any subsequent LOAD's vaddr — that's what makes the last code huge
    # page eligible. This is what end-aligning vaddr_delta gives us; a
    # start-aligning delta puts subsequent LOADs back into RE's last chunk.
    check_re_chunk_isolation('test1_huge.exe')

    # Regression: p_offset and p_vaddr of the exec LOAD must agree
    # modulo 2MB. The transformation should establish this property
    # whether the input had it or not.
    check_offset_vaddr_mod_2mb_match('test1_huge.exe')

    # Check debug info
    print("Checking debug info...")
    gdb_output = run_command(['gdb', '-batch', '-ex', 'file test1_huge.exe', 
                            '-ex', 'br calculate', '-ex', 'run'])
    if 'Breakpoint 1 at' not in gdb_output:
        raise RuntimeError("Debug info verification failed")

    print("Basic tests passed!")

def test_tls():
    """Test thread-local storage functionality"""
    print("\n=== Testing Thread-Local Storage (TLS) ===")
    
    # Compile TLS test program
    print("Compiling TLS test program...")
    run_command(['gcc', '-g', '-pthread', '-pie', 'test_tls.c', '-o', 'test_tls.exe'])
    
    # Run original program
    print("Running original TLS program...")
    original_output = run_command(['./test_tls.exe'])
    print("Original TLS output captured")
    
    # Run hugifier on TLS executable
    print("Running hugifier on TLS executable...")
    run_command(['../bin/hugifier', 'test_tls.exe', 'test_tls_huge.exe'])
    
    # Make file executable
    os.chmod('test_tls_huge.exe', 0o755)
    
    # Run modified TLS program
    print("Running modified TLS program...")
    modified_output = run_command(['./test_tls_huge.exe'])
    print("Modified TLS output captured")
    
    # Compare outputs - they should be functionally equivalent
    # Note: Thread scheduling might cause output order differences
    # so we check for key TLS functionality markers
    if "TLS test completed successfully!" not in modified_output:
        raise RuntimeError("TLS test failed - completion message not found")
    
    # Check that thread-specific values are present
    if "Thread 1:" not in modified_output or "Thread 2:" not in modified_output:
        raise RuntimeError("TLS test failed - thread outputs missing")
    
    # Check segment alignment for TLS executable
    check_segment_alignment('test_tls_huge.exe')
    
    print("TLS tests passed!")

def test_tls_relocations():
    """Test TLS relocations are preserved correctly"""
    print("\n=== Testing TLS Relocations ===")
    
    # Compile TLS library
    print("Compiling TLS library...")
    run_command(['gcc', '-g', '-fPIC', '-shared', 'test_tls_relocs_lib.c', '-o', 'libtls_relocs.so'])
    
    # Compile main program with TLS relocations
    print("Compiling main program with TLS relocations...")
    run_command(['gcc', '-g', '-pthread', 'test_tls_relocs_main.c', '-L.', '-ltls_relocs', '-Wl,-rpath,.', '-o', 'test_tls_relocs.exe'])
    
    # Check for TLS relocations
    print("Checking TLS relocations...")
    reloc_output = run_command(['readelf', '-r', 'test_tls_relocs.exe'])
    tls_reloc_count = reloc_output.count('R_AARCH64_TLS')
    if tls_reloc_count == 0:
        # Try x86_64
        tls_reloc_count = reloc_output.count('R_X86_64_TLS')
    
    if tls_reloc_count > 0:
        print(f"Found {tls_reloc_count} TLS relocations")
    else:
        print("Warning: No TLS relocations found (platform may not generate them)")
    
    # Run hugifier
    print("Running hugifier on TLS binaries...")
    run_command(['../bin/hugifier', 'libtls_relocs.so', 'libtls_relocs_huge.so'])
    run_command(['../bin/hugifier', 'test_tls_relocs.exe', 'test_tls_relocs_huge.exe'])
    
    # Make executable
    os.chmod('test_tls_relocs_huge.exe', 0o755)
    
    # Run and verify output
    print("Running TLS relocation test...")
    original_output = run_command(['./test_tls_relocs.exe'])
    modified_output = run_command(['./test_tls_relocs_huge.exe'])
    
    # Check for successful completion
    if "Main thread final values:" not in modified_output:
        raise RuntimeError("TLS relocation test failed - output incomplete")
    
    print("TLS relocation tests passed!")

def test_load_layouts():
    """Regression: hugifier must work across the LOAD-segment layouts.

    1. default (modern ld -z separate-code): 4-LOAD with metadata-only first
       R segment. .rodata sits in a separate (third) R LOAD. Goes through
       the main shifting path (huge-page enablement).
    2. -z noseparate-code:                   2-LOAD with code+rodata combined
       in the first R+E segment (Oracle JDK / libjvm.so shape). Main path.
    3. lld:                                  4-LOAD with .rodata + .eh_frame*
       in the first R segment. .text RIP-references seg0 content, so the
       main shifting path would crash this binary. Routes through the new
       padding-only path that establishes
       p_offset%2MB == p_vaddr%2MB for the exec LOAD without changing any
       vaddrs. Output runs identically to the original."""
    print("\n=== Testing across LOAD-segment layouts ===")

    variants = [
        ('default',  ['gcc', '-pie', '-O2']),
        ('combined', ['gcc', '-pie', '-O2', '-Wl,-z,noseparate-code']),
    ]
    if subprocess.run(['gcc', '-fuse-ld=lld', '-x', 'c', '-', '-o', '/dev/null'],
                      input='int main(){}', capture_output=True, text=True).returncode == 0:
        variants.append(('lld', ['gcc', '-pie', '-O2', '-fuse-ld=lld']))
    else:
        print("  (lld not available — skipping rodata-in-seg0 variant)")

    for name, cmd in variants:
        src_exe = f'test1_{name}.exe'
        huge_exe = f'test1_{name}_huge.exe'
        run_command(cmd + ['test1.c', '-o', src_exe])

        original = run_command([f'./{src_exe}']).strip()
        run_command(['../bin/hugifier', src_exe, huge_exe])
        os.chmod(huge_exe, 0o755)
        modified = run_command([f'./{huge_exe}']).strip()

        if original != modified:
            raise RuntimeError(f"{name}: output mismatch (orig={original!r}, new={modified!r})")

        # Every variant must establish p_offset%2MB == p_vaddr%2MB after
        # the transform. modern paths shift to a 2MB-aligned p_vaddr;
        # lld-style clamps p_vaddr to seg0_end_after_shift and pads the
        # file to match.
        check_offset_vaddr_mod_2mb_match(huge_exe)
        # Every variant must end-align LOAD RE so the kernel can grant a
        # huge page on the last 2MB chunk of code.
        check_exec_load_end_aligned(huge_exe)
        # Every variant must keep LOAD RE's last 2MB chunk free of any
        # other LOAD's vaddr range. This is the central goal: code chunks
        # must be exclusively code.
        check_re_chunk_isolation(huge_exe)
        print(f"  {name}: {original}")

    print("Layout tests passed!")


def test_stripped():
    """Regression: hugifier must work on binaries with no DWARF debug info.

    Previously parse_elf called dwarf_get_offset_size unconditionally even when
    dwarf_elf_init returned DW_DLV_NO_ENTRY, failing with DW_DLE_DBG_NULL on any
    stripped binary (which is what virtually every distributed binary is).
    """
    print("\n=== Testing stripped binary (no DWARF) ===")

    run_command(['gcc', '-pie', 'test1.c', '-o', 'test1_stripped.exe'])
    run_command(['strip', '--strip-all', 'test1_stripped.exe'])

    readelf_out = run_command(['readelf', '-S', 'test1_stripped.exe'])
    if '.debug_info' in readelf_out:
        raise RuntimeError("Test setup error: stripped binary still has .debug_info")

    print("Running hugifier on stripped binary...")
    run_command(['../bin/hugifier', 'test1_stripped.exe', 'test1_stripped_huge.exe'])
    os.chmod('test1_stripped_huge.exe', 0o755)

    original_output = run_command(['./test1_stripped.exe'])
    modified_output = run_command(['./test1_stripped_huge.exe'])
    if original_output != modified_output:
        raise RuntimeError("Stripped binary output mismatch after hugifier!")

    check_segment_alignment('test1_stripped_huge.exe')
    print("Stripped binary tests passed!")

def main():
    # Run basic tests
    test_basic()

    # Layout-coverage regression
    test_load_layouts()

    # Regression: stripped binaries (no DWARF)
    test_stripped()

    # Run TLS tests
    test_tls()
    
    # Run TLS relocation tests if the test files exist
    if os.path.exists('test_tls_relocs_lib.c') and os.path.exists('test_tls_relocs_main.c'):
        test_tls_relocations()
    
    print("\nAll tests passed!")
    return 0

if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as e:
        print(f"Test failed: {e}", file=sys.stderr)
        sys.exit(1)
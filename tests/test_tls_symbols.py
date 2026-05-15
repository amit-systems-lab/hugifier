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

def get_tls_symbols(binary):
    """Extract TLS symbol values from binary"""
    output = run_command(['readelf', '-s', binary])
    tls_symbols = {}
    
    for line in output.splitlines():
        # Look for TLS symbols
        if ' TLS ' in line:
            parts = line.split()
            if len(parts) >= 8:
                # Extract symbol value (offset) and name
                value = parts[1]
                name = parts[7]
                if name.startswith('tls_'):
                    tls_symbols[name] = value
    
    return tls_symbols

def main():
    print("Testing TLS symbol preservation...")
    
    # Build the binaries first
    print("Building hugifier...")
    run_command(['make', '-C', '..'])
    
    # Compile test program
    print("Compiling TLS test program...")
    run_command(['gcc', '-g', '-fPIC', '-shared', 'test_tls_symbols.c', '-o', 'libtls_test.so'])
    
    # Get original TLS symbols
    print("\nOriginal TLS symbols:")
    orig_symbols = get_tls_symbols('libtls_test.so')
    for name, value in sorted(orig_symbols.items()):
        print(f"  {name}: 0x{value}")
    
    # Run hugifier
    print("\nRunning hugifier...")
    run_command(['../bin/hugifier', 'libtls_test.so', 'libtls_test_huge.so'])
    
    # Get modified TLS symbols
    print("\nModified TLS symbols:")
    mod_symbols = get_tls_symbols('libtls_test_huge.so')
    for name, value in sorted(mod_symbols.items()):
        print(f"  {name}: 0x{value}")
    
    # Compare
    print("\nVerifying TLS symbols are unchanged...")
    failed = False
    for name in orig_symbols:
        if name in mod_symbols:
            if orig_symbols[name] != mod_symbols[name]:
                print(f"ERROR: {name} changed from 0x{orig_symbols[name]} to 0x{mod_symbols[name]}")
                failed = True
            else:
                print(f"OK: {name} preserved at 0x{orig_symbols[name]}")
        else:
            print(f"ERROR: {name} missing in modified binary")
            failed = True
    
    if failed:
        print("\nTLS symbol test FAILED!")
        return 1
    else:
        print("\nTLS symbol test PASSED!")
        return 0

if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as e:
        print(f"Test failed: {e}", file=sys.stderr)
        sys.exit(1)
#!/bin/bash
# Test script to verify that tdispatch loads executables with 2MB aligned code base

set -e

echo "=== Testing tdispatch 2MB alignment ==="

# Change to the project root directory
cd "$(dirname "$0")/.."

# Check if XFS test filesystem is available
XFS_TEST_DIR="${XFS_TEST_DIR:-/tmp/xfs_test_mount}"
TEST_DIR="tests"

if [ -d "$XFS_TEST_DIR" ] && mountpoint -q "$XFS_TEST_DIR" 2>/dev/null; then
    echo "Using XFS filesystem at $XFS_TEST_DIR for better huge page support"
    TEST_DIR="$XFS_TEST_DIR"
    # Copy test source to XFS
    cp tests/test_alignment.c "$TEST_DIR/" 2>/dev/null || true
else
    echo "Note: XFS test filesystem not available. Using regular filesystem."
    echo "      For better huge page testing, run: sudo tests/setup_xfs_test.sh setup"
fi

# Build the project if not already built
if [ ! -f "bin/hugifier" ] || [ ! -f "bin/tdispatch" ]; then
    echo "Building project..."
    make clean
    make
fi

# Compile the test program
echo "Compiling test program..."
gcc -o "$TEST_DIR/test_alignment" "$TEST_DIR/test_alignment.c"

# Test 1: Run without hugifier (should fail alignment check)
echo
echo "Test 1: Running without hugifier (expecting non-aligned)..."
if "$TEST_DIR/test_alignment"; then
    echo "WARNING: Test program is already 2MB aligned without hugifier"
else
    echo "Good: Original binary is not 2MB aligned (as expected)"
fi

# Test 2: Process with hugifier and run with tdispatch
echo
echo "Test 2: Processing with hugifier and running with tdispatch..."

# Evict the original file from cache before processing
if command -v vmtouch &> /dev/null; then
    echo "Evicting original file from cache before processing..."
    vmtouch -e "$TEST_DIR/test_alignment"
fi

bin/hugifier "$TEST_DIR/test_alignment" "$TEST_DIR/test_alignment_huge"

# Evict the generated file from cache using vmtouch
echo "Evicting generated file from cache..."
if command -v vmtouch &> /dev/null; then
    vmtouch -e "$TEST_DIR/test_alignment_huge"
else
    echo "Warning: vmtouch not found, skipping cache eviction"
fi

# Run with tdispatch and capture the result
echo "Running with tdispatch (with verbose mode enabled)..."
echo "────────────────────────────────────────────────────────────────"
# Enable verbose mode for detailed eviction debugging
output=$(HUGIFIER_VERBOSE=1 bin/tdispatch "$TEST_DIR/test_alignment_huge" 2>&1) || true

# Extract and highlight important information
echo -e "\n=== TDISPATCH DEBUG OUTPUT ==="

# Show verbose debug output including eviction status
echo -e "\nDetailed Debug Output:"
echo "(Showing PMD mappings, cache eviction results, and retry attempts)"
echo ""

# Extract and format the debug information
echo "$output" | grep -B2 -A5 -E "(PMD size:|EVICTION|Before eviction|After re-mapping|Checking eviction)" | sed 's/^--$//' | while IFS= read -r line; do
    if [[ "$line" == *"PMD size: 0"* ]]; then
        echo "[FAIL] $line"
    elif [[ "$line" == *"PMD size:"* ]] && [[ ! "$line" == *"PMD size: 0"* ]]; then
        echo "[OK] $line"
    elif [[ "$line" == *"[SUCCESS] EVICTION"* ]]; then
        echo "[OK] $line"
    elif [[ "$line" == *"[FAILED] EVICTION"* ]]; then
        echo "[FAIL] $line"
    elif [[ "$line" == *"[PARTIAL] EVICTION"* ]]; then
        echo "[WARN] $line"
    elif [[ "$line" == *"RETRY"* ]]; then
        echo "[RETRY] $line"
    elif [[ "$line" == *"Before eviction:"* ]] || [[ "$line" == *"After re-mapping:"* ]] || [[ "$line" == *"Checking eviction"* ]]; then
        echo ""
        echo ">>> $line"
    elif [[ "$line" == *"Cache statistics:"* ]]; then
        echo "$line"
    elif [[ "$line" == *"Pages in cache:"* ]] || [[ "$line" == *"Dirty pages:"* ]] || [[ "$line" == *"Recently evicted:"* ]]; then
        echo "  $line"
    elif [[ "$line" == *"This may prevent"* ]]; then
        echo "  [WARN] $line"
    elif [[ -n "$line" ]]; then
        echo "$line"
    fi
done

# Show dependency analysis
echo -e "\nDependency Analysis:"
echo "$output" | grep -A20 "Dependency tree:" | grep -B20 "Summary:" || true

# Show the actual test results
echo -e "\n=== TEST PROGRAM OUTPUT ==="
echo "$output" | grep -A100 "Executing program..." | grep -A100 "════════" | tail -n +3

# Check for successful PMD mappings first, then alignment
success_count=$(echo "$output" | grep -E "PMD size: [1-9]" | wc -l)
if [ "$success_count" -gt 0 ]; then
    echo -e "\n[SUCCESS] tdispatch achieved PMD mappings (huge pages) - found $success_count successful PMD mappings"
    exit_code=0
elif echo "$output" | grep -q "Overall result: PASS"; then
    echo -e "\n[SUCCESS] tdispatch loaded the executable with 2MB aligned code base and THP eligibility"
    exit_code=0
else
    echo -e "\n[FAILURE] tdispatch did not achieve PMD mappings or proper alignment"
    exit_code=1
fi

# Additional diagnostics
echo -e "\n=== ADDITIONAL DIAGNOSTICS ==="
if echo "$output" | grep -q "PMD size: 0"; then
    echo "[WARNING] Some PMD mappings failed. This might indicate:"
    echo "   - The file system doesn't support huge pages well"
    echo "   - The kernel huge page settings need adjustment"
    echo "   - The file needs to be on a supported filesystem (XFS, ext4, etc.)"
fi

# Count successful mappings
success_count=$(echo "$output" | grep -E "PMD size: [1-9]" | wc -l)
retry_count=$(echo "$output" | grep -c "RETRY" || true)
echo -e "\nMapping Statistics:"
echo "  - Successful PMD mappings: $success_count"
echo "  - Retry attempts: $retry_count"

# Show filesystem information
echo -e "\nFilesystem Information:"
fs_type=$(stat -f -c %T "$TEST_DIR" 2>/dev/null || echo "unknown")
echo "  - Test directory: $TEST_DIR"
echo "  - Filesystem type: $fs_type"
if [ "$fs_type" = "xfs" ]; then
    echo "  - Status: Optimal (XFS supports file-backed huge pages)"
elif [[ "$fs_type" =~ ^(ext4|btrfs)$ ]]; then
    echo "  - Status: Good (may support huge pages with proper kernel config)"
else
    echo "  - Status: Limited (huge page support may be limited)"
fi

# Show actual THP usage if on XFS
if [ "$TEST_DIR" = "$XFS_TEST_DIR" ]; then
    echo -e "\nChecking actual huge page usage on XFS:"
    # Get the PID from the test output if possible, or check the file's cached pages
    if command -v xfs_bmap &> /dev/null; then
        xfs_bmap -v "$TEST_DIR/test_alignment_huge" 2>/dev/null || true
    fi
fi

# Final summary
echo -e "\n=== SUMMARY ==="
echo "The tdispatch tool performs the following operations:"
echo "1. Maps executable files with 2MB alignment for huge page support"
echo "2. Faults in the pages to trigger huge page allocation"
echo "3. Checks PMD (Page Middle Directory) to verify huge page usage"
echo "4. If initial mapping fails, evicts file from cache and retries"
echo ""
echo "Success criteria (in order of importance):"
echo "1. Non-zero PMD size - indicates actual huge page mappings (PRIMARY GOAL)"
echo "2. Code base aligned to 2MB boundary with THP eligibility (secondary)"
echo ""
echo "Note: If PMD mappings are successful, the file is already using huge pages,"
echo "      making THP eligibility status less relevant"
echo ""
echo "Verbose mode was enabled via HUGIFIER_VERBOSE=1 environment variable"
echo "to show detailed cache eviction status"

# Cleanup
rm -f "$TEST_DIR/test_alignment" "$TEST_DIR/test_alignment_huge"

exit $exit_code
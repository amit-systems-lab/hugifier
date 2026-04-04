#!/bin/bash
# Setup test environment with optional XFS support for CI/local testing

set -e

# Try to set up XFS if we have permissions
setup_xfs_if_possible() {
    # Check if we're in CI environment
    if [ -n "$CI" ] || [ -n "$GITHUB_ACTIONS" ]; then
        echo "Running in CI environment - checking XFS setup capabilities"
        
        # GitHub Actions runners might have restrictions
        if [ "$EUID" -eq 0 ] || sudo -n true 2>/dev/null; then
            echo "Attempting to set up XFS test environment..."
            if command -v mkfs.xfs &> /dev/null; then
                # Use smaller size for CI
                export LOOP_SIZE="512M"
                sudo tests/setup_xfs_test.sh setup || {
                    echo "XFS setup failed in CI - continuing without XFS"
                    return 1
                }
            else
                echo "XFS tools not available - installing..."
                if command -v apt-get &> /dev/null; then
                    sudo apt-get update && sudo apt-get install -y xfsprogs || return 1
                elif command -v dnf &> /dev/null; then
                    sudo dnf install -y xfsprogs || return 1
                fi
                sudo tests/setup_xfs_test.sh setup || return 1
            fi
            export XFS_TEST_DIR="/tmp/xfs_test_mount"
            return 0
        else
            echo "No sudo access in CI - skipping XFS setup"
            return 1
        fi
    else
        # Local environment
        if [ "$EUID" -eq 0 ] || sudo -n true 2>/dev/null; then
            echo "Setting up XFS test environment (requires sudo)..."
            sudo tests/setup_xfs_test.sh setup
            export XFS_TEST_DIR="/tmp/xfs_test_mount"
            return 0
        else
            echo "Sudo access required for XFS setup. Run with: sudo $0"
            return 1
        fi
    fi
}

# Main
if setup_xfs_if_possible; then
    echo "XFS test environment ready at $XFS_TEST_DIR"
    echo "Run tests with: XFS_TEST_DIR=$XFS_TEST_DIR make test"
else
    echo "Continuing without XFS filesystem"
    echo "Tests will run on regular filesystem (huge page support may be limited)"
fi
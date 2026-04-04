#!/bin/bash
# Script to set up XFS filesystem on loopback device for testing huge pages

set -e

# Configuration
LOOP_FILE="/tmp/xfs_test.img"
LOOP_SIZE="1G"
MOUNT_POINT="/tmp/xfs_test_mount"
XFS_OPTS="-b size=4096"  # XFS block size

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# Check if running as root
check_root() {
    if [ "$EUID" -ne 0 ]; then 
        echo -e "${RED}This script must be run as root or with sudo${NC}"
        exit 1
    fi
}

# Check dependencies
check_dependencies() {
    local missing_deps=()
    
    # Check for required commands
    for cmd in mkfs.xfs losetup mount umount; do
        if ! command -v $cmd &> /dev/null; then
            missing_deps+=($cmd)
        fi
    done
    
    if [ ${#missing_deps[@]} -ne 0 ]; then
        echo -e "${RED}Missing dependencies: ${missing_deps[*]}${NC}"
        echo "Please install:"
        echo "  Ubuntu/Debian: sudo apt-get install xfsprogs"
        echo "  Fedora/RHEL:  sudo dnf install xfsprogs"
        exit 1
    fi
}

# Clean up function
cleanup() {
    echo -e "${YELLOW}Cleaning up...${NC}"
    
    # Unmount if mounted
    if mountpoint -q "$MOUNT_POINT" 2>/dev/null; then
        umount "$MOUNT_POINT" || true
    fi
    
    # Detach loop device
    if [ -n "$LOOP_DEV" ] && [ -e "$LOOP_DEV" ]; then
        losetup -d "$LOOP_DEV" 2>/dev/null || true
    fi
    
    # Remove mount point
    [ -d "$MOUNT_POINT" ] && rmdir "$MOUNT_POINT" 2>/dev/null || true
}

# Setup function
setup_xfs() {
    echo -e "${GREEN}Setting up XFS test environment${NC}"
    
    # Clean up any existing setup
    cleanup
    
    # Create loop file
    echo "Creating loop file: $LOOP_FILE"
    dd if=/dev/zero of="$LOOP_FILE" bs=1M count=1024 status=progress
    
    # Set up loop device
    echo "Setting up loop device..."
    LOOP_DEV=$(losetup -f --show "$LOOP_FILE")
    echo "Loop device: $LOOP_DEV"
    
    # Create XFS filesystem
    echo "Creating XFS filesystem..."
    mkfs.xfs $XFS_OPTS "$LOOP_DEV"
    
    # Create mount point
    echo "Creating mount point: $MOUNT_POINT"
    mkdir -p "$MOUNT_POINT"
    
    # Mount filesystem
    echo "Mounting XFS filesystem..."
    mount -t xfs "$LOOP_DEV" "$MOUNT_POINT"
    
    # Set permissions so tests can write
    chmod 777 "$MOUNT_POINT"
    
    # Verify mount
    if mountpoint -q "$MOUNT_POINT"; then
        echo -e "${GREEN}XFS filesystem mounted successfully at $MOUNT_POINT${NC}"
        
        # Show filesystem info
        echo -e "\nFilesystem info:"
        df -h "$MOUNT_POINT"
        mount | grep "$MOUNT_POINT"
        
        # Check if huge pages are supported
        echo -e "\nChecking huge page support:"
        if xfs_info "$MOUNT_POINT" | grep -q "bigtime=1"; then
            echo -e "${GREEN}XFS filesystem supports advanced features${NC}"
        fi
        
        # Export for test scripts
        echo -e "\nExport this in your test scripts:"
        echo "export XFS_TEST_DIR=$MOUNT_POINT"
        
        return 0
    else
        echo -e "${RED}Failed to mount XFS filesystem${NC}"
        return 1
    fi
}

# Teardown function
teardown_xfs() {
    echo -e "${YELLOW}Tearing down XFS test environment${NC}"
    
    cleanup
    
    # Remove loop file
    if [ -f "$LOOP_FILE" ]; then
        rm -f "$LOOP_FILE"
        echo "Removed loop file: $LOOP_FILE"
    fi
    
    echo -e "${GREEN}XFS test environment removed${NC}"
}

# Main script
case "${1:-setup}" in
    setup)
        check_root
        check_dependencies
        trap cleanup EXIT
        setup_xfs
        trap - EXIT  # Don't cleanup on normal exit
        ;;
    teardown|cleanup)
        check_root
        teardown_xfs
        ;;
    status)
        if mountpoint -q "$MOUNT_POINT" 2>/dev/null; then
            echo -e "${GREEN}XFS test filesystem is mounted at $MOUNT_POINT${NC}"
            df -h "$MOUNT_POINT"
        else
            echo -e "${YELLOW}XFS test filesystem is not mounted${NC}"
        fi
        ;;
    *)
        echo "Usage: $0 {setup|teardown|cleanup|status}"
        echo ""
        echo "  setup    - Create and mount XFS test filesystem"
        echo "  teardown - Unmount and remove XFS test filesystem"
        echo "  cleanup  - Same as teardown"
        echo "  status   - Check if XFS test filesystem is mounted"
        exit 1
        ;;
esac
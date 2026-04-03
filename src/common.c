#include "syscall.h"
#include "common.h"

#include <stdbool.h>
#include <stdint.h>

#ifndef ENOSYS
#define ENOSYS 38  /* Invalid system call number */
#endif

// Architecture detection
#ifdef __aarch64__
#define IS_ARM64 1
#else
#define IS_ARM64 0
#endif

// Global verbose flag - set by tdispatch or tpromote
int g_verbose = 0;

// Cache for fd to filename mapping
#define MAX_FD_CACHE 16
static struct {
    int fd;
    char filename[256];
} fd_cache[MAX_FD_CACHE];
static int fd_cache_count = 0;

// Get filename from fd (with caching)
static const char *get_filename_from_fd(int fd) {
    // Check cache first
    for (int i = 0; i < fd_cache_count; i++) {
        if (fd_cache[i].fd == fd) {
            return fd_cache[i].filename;
        }
    }
    
    // Not in cache, need to retrieve it
    static char proc_path[64];
    static char filename[256];
    
    // Build /proc/self/fd/[fd]
    char *p = proc_path;
    kstrcpy(p, "/proc/self/fd/");
    p += kstrlen(p);
    p += kint_to_str(p, fd);
    
    // Read the symlink
    ssize_t len = kreadlink(proc_path, filename, sizeof(filename) - 1);
    if (len > 0) {
        filename[len] = '\0';
        
        // Add to cache if there's space
        if (fd_cache_count < MAX_FD_CACHE) {
            fd_cache[fd_cache_count].fd = fd;
            kstrcpy(fd_cache[fd_cache_count].filename, filename);
            fd_cache_count++;
        }
        
        return filename;
    }
    
    return "<unknown>";
}

// Debug print with filename
static inline void pr_debug_fd(int fd, const char *msg) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(get_filename_from_fd(fd));
        print(": ");
        print(msg);
    }
}

// Simple debug print
static inline void pr_debug(const char *msg) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(msg);
    }
}

// Debug print helpers that check verbose flag
static inline void debug_print(const char *msg) {
    pr_debug(msg);
}

static inline void debug_print_str(const char *prefix, const char *str) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(prefix);
        print(str);
    }
}

static inline void debug_print_hex(const char *prefix, unsigned long val) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(prefix);
        print_hex(val);
    }
}

static inline void debug_print_num(const char *prefix, int num) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(prefix);
        print_num(num);
    }
}

// Debug print helpers with newlines
static inline void debug_println(const char *msg) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(msg);
        print("\n");
    }
}

static inline void debug_print_str_ln(const char *prefix, const char *str) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(prefix);
        print(str);
        print("\n");
    }
}

static inline void debug_print_hex_ln(const char *prefix, unsigned long val) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(prefix);
        print_hex(val);
        print("\n");
    }
}

static inline void debug_print_num_ln(const char *prefix, int num) {
    if (g_verbose) {
        print("[DEBUG] ");
        print(prefix);
        print_num(num);
        print("\n");
    }
}

// Helper function to convert an integer to a string
// Returns the number of characters written to the buffer
int kint_to_str(char *buffer, int num) {
    int i = 0;
    int len = 0;
    char temp[32];  // Temporary buffer for digits
    
    // Handle 0 specially
    if (num == 0) {
        buffer[0] = '0';
        buffer[1] = '\0';
        return 1;
    }
    
    // Handle negative numbers
    if (num < 0) {
        buffer[i++] = '-';
        num = -num;
    }
    
    // Extract digits in reverse order
    while (num > 0) {
        temp[len++] = '0' + (num % 10);
        num /= 10;
    }
    
    // Copy digits in correct order
    while (len > 0) {
        buffer[i++] = temp[--len];
    }
    
    buffer[i] = '\0';
    return i;
}

// Buffer sizes for /proc/[pid]/smaps parsing
#define SMAPS_FILENAME_SIZE 64
#define SMAPS_BUFFER_SIZE 4096
#define SMAPS_LINE_SIZE 256

// Helper function to parse KB value from smaps line
static unsigned long parse_kb_value(const char *line) {
    // Find the colon
    const char *colon = kstrchr(line, ':');
    if (!colon) return 0;
    
    // Skip whitespace after colon
    const char *p = colon + 1;
    while (*p == ' ' || *p == '\t') p++;
    
    // Parse number
    return kstrtoull(p, NULL, 10);
}

// Find FilePmdMapped value for a specific address in /proc/pid/smaps
unsigned long find_file_pmd_mapped(int pid, unsigned long target_addr) {
    char filename[SMAPS_FILENAME_SIZE];
    char buffer[SMAPS_BUFFER_SIZE];
    char line[SMAPS_LINE_SIZE];
    unsigned long line_pos = 0;
    int fd, bytes_read;
    bool in_target_range = false;
    
    // Build filename: /proc/[pid]/smaps
    char *p = filename;
    kstrcpy(p, "/proc/");
    p += kstrlen(p);
    
    // Convert pid to string using our helper function
    p += kint_to_str(p, pid);
    
    kstrcpy(p, "/smaps");
    
    // Open file
    fd = kopen(filename, O_RDONLY, 0);
    if (fd < 0) {
        return 0;  // Silently fail - this is not critical
    }
    
    // Read and parse file
    while ((bytes_read = kread(fd, buffer, sizeof(buffer))) > 0) {
        for (int i = 0; i < bytes_read; i++) {
            char ch = buffer[i];
            
            if (ch == '\n' || line_pos >= sizeof(line) - 1) {
                line[line_pos] = '\0';
                
                // Check if this is a memory mapping line (contains '-')
                char *dash = kstrchr(line, '-');
                if (dash && line_pos > 0 && 
                    ((line[0] >= '0' && line[0] <= '9') || 
                     (line[0] >= 'a' && line[0] <= 'f'))) {
                    
                    // Parse start and end addresses
                    *dash = '\0';
                    unsigned long start_addr = hex_to_ulong(line);
                    unsigned long end_addr = hex_to_ulong(dash + 1);
                    
                    // Check if target address is in this range
                    in_target_range = (target_addr >= start_addr && target_addr < end_addr);
                }
                // Check for FilePmdMapped line in target range
                else if (in_target_range && kstrncmp(line, "FilePmdMapped:", 14) == 0) {
                    unsigned long value = parse_kb_value(line);
                    kclose(fd);
                    return value;
                }
                
                line_pos = 0;
            } else {
                line[line_pos++] = ch;
            }
        }
    }
    
    kclose(fd);
    return 0; // Not found
}

// Debug function to check if pages are in cache using cachestat
// Returns number of pages in cache, -1 on error
long check_pages_in_cache_fd(int fd, size_t offset, size_t length) {
    struct cachestat_range range;
    struct cachestat stats = {0}; // Initialize to zero
    
    range.off = offset;
    range.len = length;
    
    // Call cachestat to check cache status
    int ret = kcachestat(fd, &range, &stats, 0);
    
    if (ret < 0) {
        if (g_verbose) {
            pr_debug_fd(fd, "cachestat failed with error: ");
            print_num(-ret);
            if (ret == -ENOSYS) {
                print(" (syscall not available - kernel too old?)\n");
            } else {
                print("\n");
            }
        }
        return -1;
    }
    
    size_t page_size = 4096;
    size_t total_pages = (length + page_size - 1) / page_size;
    
    if (g_verbose) {
        pr_debug_fd(fd, "Cache statistics:\n");
        print("    - Pages in cache: ");
        print_num(stats.nr_cache);
        print(" / ");
        print_num(total_pages);
        print("\n");
        print("    - Dirty pages: ");
        print_num(stats.nr_dirty);
        print("\n");
        print("    - Recently evicted: ");
        print_num(stats.nr_recently_evicted);
        print("\n");
    }
    
    return stats.nr_cache;
}

// Debug function to verify eviction was successful
void debug_check_eviction_fd(int fd, size_t offset, size_t length, const char *operation) {
    if (!g_verbose) return;
    
    pr_debug_fd(fd, "Checking eviction after ");
    print(operation);
    print(":\n");
    
    long pages = check_pages_in_cache_fd(fd, offset, length);
    if (pages < 0) {
        pr_debug_fd(fd, "cachestat check failed\n");
    } else {
        size_t page_size = 4096;
        size_t total_pages = (length + page_size - 1) / page_size;
        
        if (pages == 0) {
            pr_debug_fd(fd, "[SUCCESS] EVICTION SUCCESSFUL - all pages evicted from cache\n");
        } else if (pages < (long)(total_pages / 10)) {  // Less than 10% remaining
            pr_debug_fd(fd, "[PARTIAL] EVICTION MOSTLY SUCCESSFUL - only ");
            print_num(pages);
            print(" pages (");
            print_num((pages * 100) / total_pages);
            print("%) still in cache\n");
        } else {
            pr_debug_fd(fd, "[FAILED] EVICTION FAILED - ");
            print_num(pages);
            print(" pages (");
            print_num((pages * 100) / total_pages);
            print("%) still in cache after eviction\n");
            pr_debug("  This may prevent huge page allocation\n");
        }
    }
}

#define MAX_EVICTION_RETRIES 3

// Forward declarations
bool is_range_huge_page_eligible(uintptr_t start, uintptr_t end);

// Common retry logic for file mapping with huge pages
static bool do_mapping_retry(int fd, void *addr, size_t size, off_t offset, 
                             pid_t pid, int prot) {
    bool retry = false;
    int err;
    
    do {
        // After mapping, advise for huge pages and fault in
        kmadvise(addr, size, MADV_HUGEPAGE);
        fault_in_thp(addr, size);
        
        // Check pages in cache after mapping (only in verbose mode)
        if (g_verbose && retry) {
            pr_debug_fd(fd, "After re-mapping:\n");
            check_pages_in_cache_fd(fd, offset, size);
        }
        
        unsigned long pmd_size = find_file_pmd_mapped(pid, (unsigned long)addr);
        if (g_verbose) {
            pr_debug_fd(fd, "PMD size: ");
            print_num(pmd_size);
            print("\n");
        }
        
        // Retry only once if we didn't get the expected huge pages
        retry = !retry && (pmd_size != round_down(size, HUGE_PAGE_SIZE) / 1024);

        if (retry) {
            // Full eviction logic for fresh mappings (tdispatch)
            // Unmap the memory for fresh mapping
            kmunmap(addr, size);
            
            // Evict from page cache
            err = kfadvise64(fd, offset, size, POSIX_FADV_DONTNEED);
            if (err < 0) {
                debug_println("[ERROR] fadvise failed");
                return false;
            }
            
            // Always check if eviction was successful
            long pages_in_cache = check_pages_in_cache_fd(fd, offset, size);
            
            // If pages still in cache, try fsync to flush
            if (pages_in_cache > 0) {
                pr_debug_fd(fd, "Pages still in cache after fadvise, trying fsync...\n");
                kfsync(fd);
                
                 // Check again after fsync
                pages_in_cache = check_pages_in_cache_fd(fd, offset, size);
                
                // If still in cache, retry with delays
                if (pages_in_cache > 0) {
                    int eviction_retry;
                    for (eviction_retry = 0; eviction_retry < MAX_EVICTION_RETRIES && pages_in_cache > 0; eviction_retry++) {
                        if (g_verbose) {
                            pr_debug_fd(fd, "Pages still in cache, eviction retry ");
                            print_num(eviction_retry + 1);
                            print("/");
                            print_num(MAX_EVICTION_RETRIES);
                            print(" with 1ms delay...\n");
                        }
                        struct ktimespec delay = {0, 1000000}; // 1ms
                        knanosleep(&delay, NULL);
                        
                        // Check again
                        pages_in_cache = check_pages_in_cache_fd(fd, offset, size);
                    }
                }
            }
            
            // Print final eviction status
            debug_check_eviction_fd(fd, offset, size, "POSIX_FADV_DONTNEED + fsync + delay");
            
            debug_println("RETRY");
            
            // Remap for fresh mapping with original protection flags
            char *file_map = kmmap(addr, size, prot, MAP_PRIVATE | MAP_FIXED, fd, offset);
            if ((long)file_map < 0 || file_map != addr) {
                debug_println("[ERROR] File remapping failed");
                return false;
            }
        }
    } while (retry);
    
    return true;
}

// Common function to map a file with 2MB alignment and retry logic
char *map_file_aligned_with_retry(int fd, size_t size, pid_t pid) {
    char *initial_map;
    char *aligned_map;
    
    // Check if file is large enough for huge pages
    if (!is_range_huge_page_eligible(0, size)) {
        debug_println("File too small for huge pages, skipping");
        // Just do a regular mapping without huge pages
        char *file_map = kmmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
        if ((long)file_map < 0) {
            print("[ERROR] File mapping failed\n");
            return NULL;
        }
        return file_map;
    }
    
    // Allocate a region larger than file size to ensure we can find a 2MB aligned address
    size_t alloc_size = size + HUGE_PAGE_SIZE;
    initial_map = kmmap(NULL, alloc_size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if ((long)initial_map < 0) {
        print("[ERROR] Memory allocation failed\n");
        return NULL;
    }
    
    pr_debug_fd(fd, "Reading to memory\n");
    aligned_map = (char *)round_up((uintptr_t)initial_map, HUGE_PAGE_SIZE);
    
    // Map the file at the aligned address with MAP_FIXED
    char *file_map = kmmap(aligned_map, size, PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, 0);
    if ((long)file_map < 0) {
        print("[ERROR] File mapping failed\n");
        kmunmap(initial_map, alloc_size);
        return NULL;
    }
    
    // Unmap the unused prefix and suffix of the anonymous reservation
    size_t prefix_size = (uintptr_t)aligned_map - (uintptr_t)initial_map;
    if (prefix_size > 0)
        kmunmap(initial_map, prefix_size);
    size_t suffix_start = (uintptr_t)aligned_map + size;
    size_t suffix_size = ((uintptr_t)initial_map + alloc_size) - suffix_start;
    if (suffix_size > 0)
        kmunmap((void *)suffix_start, suffix_size);

    // Use common retry logic
    if (!do_mapping_retry(fd, aligned_map, size, 0, pid, PROT_READ)) {
        kmunmap(aligned_map, size);
        return NULL;
    }

    return aligned_map;
}

// Common function to map a file segment with 2MB alignment and retry logic
void *map_file_segment_aligned_with_retry(int fd, void *addr, size_t size, off_t offset, int prot, pid_t pid) {
    if (g_verbose) {
        pr_debug_fd(fd, "map_file_segment_aligned_with_retry called\n");
    }
    
    // Check if range is suitable for huge pages
    if (!is_range_huge_page_eligible((uintptr_t)addr, (uintptr_t)addr + size)) {
        pr_debug_fd(fd, "Segment too small for huge pages, skipping\n");
        return addr; // Already mapped, just return
    }
    
    if (g_verbose) {
        pr_debug_fd(fd, "Attempting to remap segment\n");
    }
    
    // Attempt to remap the segment with MAP_FIXED
    void *p = kmmap(addr, size, prot, MAP_PRIVATE | MAP_FIXED, fd, offset);
    if (p != addr) {
        if (g_verbose) {
            pr_debug_fd(fd, "kmmap failed, expected ");
            print_hex((uintptr_t)addr);
            print(" but got ");
            print_hex((uintptr_t)p);
            print("\n");
        }
        return NULL;
    }
    
    if (g_verbose) {
        pr_debug_fd(fd, "kmmap succeeded, calling do_mapping_retry\n");
    }
    
    // Use common retry logic
    if (!do_mapping_retry(fd, addr, size, offset, pid, prot)) {
        pr_debug_fd(fd, "do_mapping_retry failed\n");
        return NULL;
    }
    
    pr_debug_fd(fd, "map_file_segment_aligned_with_retry completed successfully\n");
    return addr;
}

// Check if range is large enough for huge pages
bool is_range_huge_page_eligible(uintptr_t start, uintptr_t end) {
    uintptr_t aligned_start = round_up(start, HUGE_PAGE_SIZE);
    uintptr_t aligned_end = round_down(end, HUGE_PAGE_SIZE);
    return aligned_start < aligned_end;
}

// Fault in a single address
void fault_in_address(void *addr) {
    volatile unsigned char *ptr = (unsigned char *)addr;
    volatile unsigned char dummy;
    dummy = *ptr;
    (void)dummy;
}

// Fault in pages for THP (Transparent Huge Pages)
// On ARM64: Uses 64KB strides at edges and 2MB strides in the middle
// TODO: ARM64 should use 64KB strides at unaligned edges for ContPTE support (needs testing)
void fault_in_thp(void *addr, size_t length) {
    uintptr_t start = (uintptr_t)addr;
    uintptr_t end = start + length;
    
    uintptr_t aligned_start = round_up(start, HUGE_PAGE_SIZE);
    uintptr_t aligned_end = round_down(end, HUGE_PAGE_SIZE);
    
    // Common middle part: 2MB strides (shared between all architectures)
    for (uintptr_t offset = aligned_start; offset < aligned_end; offset += HUGE_PAGE_SIZE) {
        fault_in_address((void *)offset);
    }
}

void __stack_chk_fail(void) {
    kexit(1);
}

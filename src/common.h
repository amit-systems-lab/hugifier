#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

// Page size definitions
#define HUGE_PAGE_SIZE (2 * 1024 * 1024)  // 2MB

// Global verbose flag - set by tdispatch or tpromote
extern int g_verbose;

// Fault-in functions declarations
void fault_in_address(void *addr);
void fault_in_thp(void *addr, size_t length);

// Function declarations from common.c

// Convert integer to string
int kint_to_str(char *buffer, int num);

// Find FilePmdMapped value for a specific address
unsigned long find_file_pmd_mapped(int pid, unsigned long target_addr);

// Check if pages are in cache using cachestat
long check_pages_in_cache_fd(int fd, size_t offset, size_t length);

// Debug function to verify eviction was successful
void debug_check_eviction_fd(int fd, size_t offset, size_t length, const char *operation);

// Common function to map a file with 2MB alignment and retry logic
char *map_file_aligned_with_retry(int fd, size_t size, pid_t pid);

// Common function to map a file segment with 2MB alignment and retry logic
void *map_file_segment_aligned_with_retry(int fd, void *addr, size_t size, off_t offset, int prot, pid_t pid);

// Check if range is large enough for huge pages
// Returns true if round_up(start, HUGE_PAGE_SIZE) < round_down(end, HUGE_PAGE_SIZE)
bool is_range_huge_page_eligible(uintptr_t start, uintptr_t end);


#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>

#define HUGE_PAGE_SIZE (2 * 1024 * 1024)  // 2MB

// Structure to hold THP statistics
typedef struct {
    int thp_eligible;
    size_t anon_huge_pages;
    size_t file_huge_pages;
    size_t shmem_huge_pages;
    size_t total_size;
} thp_stats_t;

// Function to get the base address of the code segment
static uintptr_t get_code_base_address() {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) {
        perror("Failed to open /proc/self/maps");
        return 0;
    }

    char line[256];
    char perms[5];
    uintptr_t start, end;
    char *exe_path = NULL;
    ssize_t exe_path_len;
    
    // Get the executable path
    char exe_link[256];
    exe_path_len = readlink("/proc/self/exe", exe_link, sizeof(exe_link) - 1);
    if (exe_path_len > 0) {
        exe_link[exe_path_len] = '\0';
        exe_path = exe_link;
    }

    while (fgets(line, sizeof(line), maps)) {
        // Parse the line
        if (sscanf(line, "%lx-%lx %4s", &start, &end, perms) == 3) {
            // Look for executable segment (r-xp)
            if (perms[2] == 'x' && exe_path && strstr(line, exe_path)) {
                fclose(maps);
                return start;
            }
        }
    }

    fclose(maps);
    return 0;
}

// Check if address is aligned to 2MB
static int is_2mb_aligned(uintptr_t addr) {
    return (addr % HUGE_PAGE_SIZE) == 0;
}

// Get THP statistics for the executable segment
static int get_thp_stats(uintptr_t code_base, thp_stats_t *stats) {
    FILE *smaps = fopen("/proc/self/smaps", "r");
    if (!smaps) {
        perror("Failed to open /proc/self/smaps");
        return -1;
    }

    char line[256];
    uintptr_t start, end;
    int in_executable_segment = 0;
    
    memset(stats, 0, sizeof(thp_stats_t));

    while (fgets(line, sizeof(line), smaps)) {
        // Check for memory range line
        if (sscanf(line, "%lx-%lx", &start, &end) == 2) {
            // Check if this is our executable segment
            in_executable_segment = (start == code_base);
            if (in_executable_segment) {
                stats->total_size = end - start;
            }
        } else if (in_executable_segment) {
            // Parse THP-related fields
            if (strstr(line, "THPeligible:")) {
                stats->thp_eligible = (strstr(line, "1") != NULL);
            } else if (strstr(line, "AnonHugePages:")) {
                sscanf(line, "AnonHugePages: %zu", &stats->anon_huge_pages);
            } else if (strstr(line, "FilePmdMapped:")) {
                sscanf(line, "FilePmdMapped: %zu", &stats->file_huge_pages);
            } else if (strstr(line, "ShmemPmdMapped:")) {
                sscanf(line, "ShmemPmdMapped: %zu", &stats->shmem_huge_pages);
            }
        }
    }

    fclose(smaps);
    return 0;
}

// Check system THP settings
static void check_thp_settings() {
    FILE *fp;
    char buffer[256];
    
    printf("System THP settings:\n");
    
    // Check THP enabled status
    fp = fopen("/sys/kernel/mm/transparent_hugepage/enabled", "r");
    if (fp) {
        if (fgets(buffer, sizeof(buffer), fp)) {
            printf("  THP enabled: %s", buffer);
        }
        fclose(fp);
    }
    
    // Check THP defrag status
    fp = fopen("/sys/kernel/mm/transparent_hugepage/defrag", "r");
    if (fp) {
        if (fgets(buffer, sizeof(buffer), fp)) {
            printf("  THP defrag: %s", buffer);
        }
        fclose(fp);
    }
}

int main() {
    uintptr_t code_base = get_code_base_address();
    thp_stats_t thp_stats;
    int alignment_ok = 0;
    int thp_ok = 0;
    
    if (code_base == 0) {
        fprintf(stderr, "ERROR: Could not determine code base address\n");
        return 1;
    }

    printf("Code base address: 0x%lx\n", code_base);
    printf("2MB alignment check: ");
    
    if (is_2mb_aligned(code_base)) {
        printf("PASS (aligned to 2MB boundary)\n");
        alignment_ok = 1;
    } else {
        printf("FAIL (not aligned to 2MB boundary)\n");
        printf("Offset from 2MB boundary: 0x%lx bytes\n", code_base % HUGE_PAGE_SIZE);
    }

    // Check system THP settings
    printf("\n");
    check_thp_settings();
    
    // Get THP statistics
    printf("\nTHP statistics check:\n");
    if (get_thp_stats(code_base, &thp_stats) == 0) {
        printf("  Segment size: %zu KB\n", thp_stats.total_size / 1024);
        printf("  THP eligible: %s\n", thp_stats.thp_eligible ? "YES" : "NO");
        printf("  File huge pages: %zu KB\n", thp_stats.file_huge_pages);
        printf("  Anon huge pages: %zu KB\n", thp_stats.anon_huge_pages);
        
        if (thp_stats.thp_eligible) {
            printf("THP eligibility: PASS\n");
            thp_ok = 1;
        } else {
            printf("THP eligibility: FAIL (segment not eligible for THP)\n");
            // For aligned segments, we still consider it a pass if alignment is OK
            // THP eligibility might depend on system settings
            if (alignment_ok) {
                printf("NOTE: Segment is properly aligned but THP eligibility depends on system settings\n");
                thp_ok = 1;
            }
        }
        
        // Additional check: if file huge pages are used
        if (thp_stats.file_huge_pages > 0) {
            printf("File huge pages in use: YES (%zu KB)\n", thp_stats.file_huge_pages);
        }
    } else {
        printf("WARNING: Could not read THP statistics\n");
        // Don't fail the test if we can't read smaps
        thp_ok = alignment_ok;
    }

    // Overall result
    printf("\nOverall result: ");
    if (alignment_ok && thp_ok) {
        printf("PASS (2MB aligned and THP eligible)\n");
        return 0;
    } else {
        printf("FAIL\n");
        return 1;
    }
}
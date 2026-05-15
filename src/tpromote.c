#define _GNU_SOURCE
#include <link.h>
#include <elf.h>
#include <dlfcn.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <stdint.h>
#include <stddef.h>
#include <fcntl.h>
#include <stdbool.h>
#include "syscall.h"
#include "common.h"

/* Global verbose flag - cached after first check */
static int verbose_mode = -1;  // -1 = uninitialized, 0 = off, 1 = on

/* Check if verbose mode is enabled via HUGIFIER_VERBOSE environment variable */
static bool is_verbose(void) {
    if (verbose_mode != -1) {
        return verbose_mode;
    }
    
    // Check environment variable
    int fd = kopen("/proc/self/environ", O_RDONLY, 0);
    if (fd < 0) {
        verbose_mode = 0;
        g_verbose = 0;  // Set global verbose flag
        return false;
    }
    
    // Read entire /proc/self/environ (typically small) to avoid
    // missing entries that span read boundaries
    char buffer[8192];
    int total = 0;
    int bytes_read;
    bool found = false;
    const char *search_key = "HUGIFIER_VERBOSE=";
    int key_len = kstrlen(search_key);

    while (total < (int)sizeof(buffer) - 1 &&
           (bytes_read = kread(fd, buffer + total, sizeof(buffer) - 1 - total)) > 0) {
        total += bytes_read;
    }

    char *p = buffer;
    while (p < buffer + total) {
        if (kstrncmp(p, search_key, key_len) == 0) {
            char value = p[key_len];
            found = (value == '1' || value == 't' || value == 'T' ||
                    value == 'y' || value == 'Y');
            goto done;
        }
        // Move to next environment variable (separated by null)
        while (p < buffer + total && *p != '\0') p++;
        p++; // Skip null terminator
    }
    
done:
    kclose(fd);
    verbose_mode = found ? 1 : 0;
    g_verbose = verbose_mode;  // Set global verbose flag
    return found;
}

/* Debug print helpers */
static inline void debug_print(const char *msg) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(msg);
    }
}

static inline void debug_print_str(const char *prefix, const char *str) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print(str);
    }
}

static inline void debug_print_hex(const char *prefix, unsigned long val) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print_hex(val);
    }
}

static inline void debug_print_num(const char *prefix, int num) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print_num(num);
    }
}

/* Debug print helpers with newlines */
static inline void debug_println(const char *msg) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(msg);
        print("\n");
    }
}

static inline void debug_print_str_ln(const char *prefix, const char *str) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print(str);
        print("\n");
    }
}

static inline void debug_print_hex_ln(const char *prefix, unsigned long val) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print_hex(val);
        print("\n");
    }
}

static inline void debug_print_num_ln(const char *prefix, int num) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print_num(num);
        print("\n");
    }
}

static inline void debug_print_num_str(const char *prefix, int num, const char *suffix) {
    if (is_verbose()) {
        print("[DEBUG] ");
        print(prefix);
        print_num(num);
        print(suffix);
    }
}

// Convenience macro for file-specific debug messages
#define DEBUG_FILE(fd, msg) do { \
    if (is_verbose()) { \
        pr_debug_fd(fd, msg); \
    } \
} while(0)

/* Tell the runtime linker which audit ABI we speak: */
unsigned int la_version(unsigned int version)
{
    (void)version; // Unused parameter
    return LAV_CURRENT;
}

static void cleanup_fd(int *fd) {
    if (*fd != -1) {
        kclose(*fd);
    }
}

static void process_load_segment(struct link_map *map, ElfW(Phdr) *phdr, const char *filename) {
    // Only process segments with read permissions
    if (!(phdr->p_flags & PF_R)) {
        debug_print_str_ln(filename, ": Skipping segment without read permissions");
        return;
    }
    
    // Convert ELF flags to mmap protection flags
    int prot = 0;
    if (phdr->p_flags & PF_R) prot |= PROT_READ;
    if (phdr->p_flags & PF_W) prot |= PROT_WRITE;
    if (phdr->p_flags & PF_X) prot |= PROT_EXEC;
    
    // p_vaddr is the virtual address of the segment in the ELF file (relative to base).
    // The actual memory address of the segment start is map->l_addr + p_vaddr.
    ElfW(Addr) current_seg_start = map->l_addr + phdr->p_vaddr;
    ElfW(Addr) current_seg_end   = current_seg_start + phdr->p_memsz;
    size_t current_seg_length = current_seg_end - current_seg_start;
    
    if (is_verbose()) {
        print("[DEBUG] ");
        print(filename);
        print(": Processing segment: start=0x");
        print_hex(current_seg_start);
        print(", end=0x");
        print_hex(current_seg_end);
        print(", length=0x");
        print_hex(current_seg_length);
        print(", prot=");
        print_num(prot);
        print("\n");
    }
    
    uintptr_t aligned_start = round_up(current_seg_start, HUGE_PAGE_SIZE);
    uintptr_t aligned_end = round_down(current_seg_end, HUGE_PAGE_SIZE);

    size_t aligned_length = aligned_end - aligned_start;

    // Check if range is suitable for huge pages
    if (!is_range_huge_page_eligible(current_seg_start, current_seg_end)) {
        if (is_verbose()) {
            print("[DEBUG] Segment too small for huge pages (aligned_start=0x");
            print_hex(aligned_start);
            print(", aligned_end=0x");
            print_hex(aligned_end);
            print(")\n");
        }
        return;
    }

    if (prot & PROT_WRITE) {
        debug_println("Skipping writable segment");
        return;
    }

    // Calculate the file offset for the aligned start
    off_t file_offset = phdr->p_offset + (aligned_start - current_seg_start);

    if (filename && filename[0] == '[') {
        debug_println("Skipping anonymous segment");
        return; // Skip anonymous segments or those without a name
    }

    // If file offset is unaligned, continue
    if (file_offset % HUGE_PAGE_SIZE != 0) {
        debug_print_hex_ln("Skipping segment with unaligned file offset: 0x", file_offset);
        return;
    }

    debug_print_str_ln("Opening file: ", filename);
    
    __attribute__((cleanup(cleanup_fd))) int fd = kopen(filename, O_RDONLY, 0);

    if (fd < 0) {
        debug_println("Failed to open file");
        return; // Failed to open file
    }

    if (is_verbose()) {
        print("[DEBUG] Calling map_file_segment_aligned_with_retry with aligned_start=0x");
        print_hex(aligned_start);
        print(", aligned_length=0x");
        print_hex(aligned_length);
        print(", file_offset=0x");
        print_hex(file_offset);
        print("\n");
        
        debug_println("About to call map_file_segment_aligned_with_retry...");
    }
    
    void *result = map_file_segment_aligned_with_retry(fd, (void*)aligned_start, aligned_length, 
                                                       file_offset, prot, kgetpid());
    
    debug_print_hex_ln("map_file_segment_aligned_with_retry returned: ", (uintptr_t)result);
    
    if (!result) {
        debug_println("map_file_segment_aligned_with_retry failed (returned NULL)");
        return;
    }
    
    debug_println("Successfully remapped segment");
    
    // Note: MADV_HUGEPAGE is already applied by do_mapping_retry to the aligned portion
    // We could apply it to the unaligned edges here if needed, but for now we'll skip it
    
    debug_print_str_ln(filename, ": Segment processing complete");
}

static unsigned int make_exe_thp_eligible(struct link_map *map,
                                          uintptr_t base,
                                          const char *filename) {
    // For PIE executables: map->l_addr = relocation offset, base = 0
    // For non-PIE executables: map->l_addr = 0, base = actual load address
    // So the actual base is always: map->l_addr + base
    
    uintptr_t actual_base = map->l_addr + base;
    
    if (actual_base == 0) { // Basic check - should never be 0
        if (filename) {
            print("[ERROR] Invalid base address for executable: ");
            print(filename);
            print("\n");
        }
        return 0;
    }
    
    // The ELF header is at the actual base address
    ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)actual_base;
    
    // Validate ELF magic number to ensure we're looking at an ELF file
    if (ehdr->e_ident[EI_MAG0] != ELFMAG0 || ehdr->e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr->e_ident[EI_MAG2] != ELFMAG2 || ehdr->e_ident[EI_MAG3] != ELFMAG3) {
        return 0; // Not a valid ELF object
    }
    
    // Get program header table info directly from ELF header
    // e_phoff is the file offset of the program header table.
    // In a mapped image, this offset is relative to the actual base address.
    ElfW(Phdr) *phdr_table = (ElfW(Phdr) *)(actual_base + ehdr->e_phoff);
    ElfW(Half) num_program_headers = ehdr->e_phnum;
    ElfW(Half) size_of_program_header_entry = ehdr->e_phentsize;
    
    if (ehdr->e_phoff == 0 || num_program_headers == 0 || 
        size_of_program_header_entry != sizeof(ElfW(Phdr))) {
        return 0;  /* Invalid program header information in ELF header */
    }
    
    /* Process all PT_LOAD segments */
    int load_segments_found = 0;
    for (int i = 0; i < num_program_headers; ++i) {
        if (phdr_table[i].p_type != PT_LOAD) {
            continue;
        }
        
        load_segments_found++;
        if (is_verbose()) {
            print("[DEBUG] Processing PT_LOAD segment ");
            print_num(load_segments_found);
            print(" of program header ");
            print_num(i);
            print("\n");
        }
        
        /* Pass map, phdr entry, and actual_base to process_load_segment */
        process_load_segment(map, &phdr_table[i], filename ? filename : map->l_name);
    }
    
    if (load_segments_found == 0) {
        debug_println("No PT_LOAD segments found!");
    } else {
        debug_print_num_str("Processed ", load_segments_found, " PT_LOAD segments\n");
    }
    
    return 0; // Continue processing other objects
}

/*
 * la_objopen is called once for each shared object immediately after
 * its segments have been mmap()ed, but before relocations or constructors.
 *
 * We use map->l_addr and the dynamic-phdr tags to find the full [start,end)
 * of all PT_LOAD segments, align them to 2 MiB, and madvise for THP.
 */
unsigned int la_objopen(struct link_map *map, Lmid_t lmid, uintptr_t *cookie) {
    (void)lmid;   // Unused parameter
    (void)cookie; // Unused parameter

    return make_exe_thp_eligible(map, 0, map->l_name);
}

/* Get _r_debug and entry point from auxv */
static struct r_debug *get_r_debug(ElfW(Addr) *entry_point) {
    int fd = kopen("/proc/self/auxv", 0, 0);
    if (fd < 0) return NULL;
    
    ElfW(auxv_t) auxv_entry;
    ElfW(Phdr) *phdr = NULL;
    size_t phnum = 0;
    
    while (kread(fd, &auxv_entry, sizeof(auxv_entry)) == sizeof(auxv_entry)) {
        if (auxv_entry.a_type == AT_NULL) break;
        switch (auxv_entry.a_type) {
            case AT_PHDR:
                phdr = (ElfW(Phdr) *)auxv_entry.a_un.a_val;
                break;
            case AT_PHNUM:
                phnum = auxv_entry.a_un.a_val;
                break;
            case AT_ENTRY:
                if (entry_point) *entry_point = auxv_entry.a_un.a_val;
                break;
        }
    }
    
    kclose(fd);
    
    if (!phdr || !phnum) return NULL;
    
    /* Calculate base address (for the loader, not main exe) */
    ElfW(Addr) base = 0;
    for (size_t i = 0; i < phnum; i++) {
        if (phdr[i].p_type == PT_PHDR) {
            base = (ElfW(Addr))phdr - phdr[i].p_vaddr;
            break;
        }
    }
    
    /* Find dynamic section */
    ElfW(Dyn) *dyn = NULL;
    for (size_t i = 0; i < phnum; i++) {
        if (phdr[i].p_type == PT_DYNAMIC) {
            dyn = (ElfW(Dyn) *)(base + phdr[i].p_vaddr);
            break;
        }
    }
    
    if (!dyn) return NULL;
    
    /* Find DT_DEBUG */
    for (; dyn->d_tag != DT_NULL; dyn++) {
        if (dyn->d_tag == DT_DEBUG) {
            return (struct r_debug *)dyn->d_un.d_ptr;
        }
    }
    
    return NULL;
}

/* Check if executable is PIE by reading ELF header */
static bool is_pie_executable(const char *exe_path) {
    __attribute__((cleanup(cleanup_fd))) int fd = kopen(exe_path, O_RDONLY, 0);
    if (fd < 0) {
        return false;
    }
    
    ElfW(Ehdr) ehdr;
    if (kread(fd, &ehdr, sizeof(ehdr)) != sizeof(ehdr)) {
        return false;
    }
    
    /* ET_DYN = PIE or shared library, ET_EXEC = non-PIE */
    return ehdr.e_type == ET_DYN;
}

/* Get base address for non-PIE executables */
static ElfW(Addr) get_nonpie_base_address(struct link_map *lm, const char *exe_path) {
    /* Internal glibc link_map has additional fields after the public ones */
    typedef long int Lmid_t;  /* Namespace ID type */
    struct link_map_internal {
        /* Public fields */
        ElfW(Addr) l_addr;
        char *l_name;
        ElfW(Dyn) *l_ld;
        struct link_map *l_next, *l_prev;
        
        /* Internal fields (glibc 2.29+) - be careful, this is not stable ABI */
        struct link_map *l_real;
        Lmid_t l_ns;
        void *l_libname;  /* Using void* to avoid defining libname_list */
        
        /* The fields we want (added in glibc 2.29) */
        ElfW(Addr) l_map_start, l_map_end;
    } *lmi = (struct link_map_internal *)lm;
    
    /* Try to use l_map_start if available */
    if ((void *)&lmi->l_map_start < (void *)((char *)lmi + 1024)) {
        ElfW(Addr) map_start = lmi->l_map_start;
        if (map_start != 0 && map_start < 0x800000000000UL) {  /* Sanity check */
            debug_print_hex_ln("Found l_map_start: 0x", map_start);
            return map_start;
        }
    }
   
    /* Fallback to reading the ELF file */
    debug_println("Fallback: reading ELF file to find base address");
    __attribute__((cleanup(cleanup_fd))) int fd = kopen(exe_path, O_RDONLY, 0);
    if (fd < 0) {
        debug_println("Failed to open executable file");
        return 0;
    }
    ElfW(Ehdr) ehdr;
    if (kread(fd, &ehdr, sizeof(ehdr)) != sizeof(ehdr)) {
        debug_println("Failed to read ELF header");
        return 0;
    }
    if (klseek(fd, ehdr.e_phoff, 0) != (off_t)ehdr.e_phoff) {
        debug_println("Failed to seek to program headers");
        return 0;
    }
    for (int i = 0; i < ehdr.e_phnum; i++) {
        ElfW(Phdr) phdr;
        if (kread(fd, &phdr, sizeof(phdr)) != sizeof(phdr)) {
            debug_println("Failed to read program header");
            return 0;
        }
        
        if (phdr.p_type == PT_LOAD) {
            debug_print_hex_ln("Found PT_LOAD with p_vaddr: 0x", phdr.p_vaddr);
            return phdr.p_vaddr;
        }
    }
    debug_println("No PT_LOAD segment found");
    return 0;
}

/// @brief 
/// @param cookie 
void la_preinit(uintptr_t *cookie) {
    (void)cookie;
    
    /* Get exe path */
    char exe_path[4096];
    ssize_t len = kreadlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (len == -1) return;
    exe_path[len] = '\0';

    debug_print_str_ln("Executable path:", exe_path);
    
    /* Get _r_debug and entry point */
    ElfW(Addr) entry_point = 0;
    struct r_debug *r_debug_ptr = get_r_debug(&entry_point);
    if (!r_debug_ptr || !r_debug_ptr->r_map) return;
    
    /* Find main executable in link_map */
    struct link_map *lm;
    debug_println("Searching for executable in link_map...");
    for (lm = r_debug_ptr->r_map; lm; lm = lm->l_next) {
        if (is_verbose()) {
            print("[DEBUG] Link map entry: name='");
            print(lm->l_name ? lm->l_name : "(null)");
            print("', l_addr=0x");
            print_hex(lm->l_addr);
            print("\n");
        }
        
        if (lm->l_name == NULL || lm->l_name[0] == '\0' ||
            kstrcmp(lm->l_name, exe_path) == 0) {
            debug_println("Found main executable");
            break;
        }
    }
    
    if (!lm) {
        debug_println("Main executable not found in link_map");
        return;
    }
    
    /* For PIE executables, l_addr contains the load offset
     * For non-PIE executables, l_addr is 0 and we need to find the actual base */
    uintptr_t base = 0;
    if (lm->l_addr == 0) {
        /* Check if this is actually PIE or non-PIE */
        if (is_pie_executable(exe_path)) {
            debug_println("PIE executable loaded at preferred address (l_addr=0)");
            /* For PIE at preferred address, base = l_addr = 0 is correct */
            base = 0;
        } else {
            debug_println("Non-PIE executable, finding actual base address...");
            base = get_nonpie_base_address(lm, exe_path);
            if (base == 0) {
                debug_println("get_nonpie_base_address returned 0, cannot proceed");
                return;
            }
        }
    } else {
        debug_print_hex_ln("PIE executable with l_addr: 0x", lm->l_addr);
        /* For PIE with relocation, base = 0 (we use l_addr in calculations) */
        base = 0;
    }

    /* Now you have the correct base address for both PIE and non-PIE */
    (void)make_exe_thp_eligible(lm, base, exe_path);  /* base address is in 'base' variable */
}

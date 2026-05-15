#define _GNU_SOURCE
#include <elf.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <stdbool.h>

#include "syscall.h"
#include "common.h"
#include "libpaths.h"

static pid_t pid = -1;

// File reading with dynamic memory allocation
#define MAX_FILES 100

static struct {
    char *buffer;
    size_t size;
    int used;
} file_pool[MAX_FILES];

static int pool_index = 0;


static long read_file(const char *path, char **buffer) {
    int fd;

    if (pool_index >= MAX_FILES) {
        print("[ERROR] Too many files loaded\n");
        return -1;
    }
     
    fd = kopen(path, O_RDONLY, 0);
    if (fd < 0) {
        return -1;
    }

    // Get file size
    long size = klseek(fd, 0, SEEK_END);
    if (size < 0) {
        goto do_err;
    }
   
    // Seek back to beginning for mapping
    klseek(fd, 0, SEEK_SET);
    
    // Map the file with aligned address
    char *aligned_map = map_file_aligned_with_retry(fd, size, pid);
    if (!aligned_map) {
        goto do_err;
    }
    
    file_pool[pool_index].buffer = aligned_map;
    file_pool[pool_index].size = size;
    file_pool[pool_index].used = 1;
    *buffer = aligned_map;
    pool_index++;
    
    kclose(fd);
    return size;
do_err:
    kclose(fd);
    return -1;
}


static void cleanup_file_pool(void) {
    for (int i = 0; i < pool_index; i++) {
        if (file_pool[i].used && file_pool[i].buffer) {
            kmunmap(file_pool[i].buffer, file_pool[i].size);
            file_pool[i].buffer = NULL;
            file_pool[i].used = 0;
        }
    }
}

// Dependency tracking
#define MAX_DEPS 200
#define DEP_NAME_SIZE 256
#define DEP_PATH_SIZE 512
static struct {
    char name[DEP_NAME_SIZE];
    char path[DEP_PATH_SIZE];
    bool missing;
} dependencies[MAX_DEPS];
static int dep_count = 0;
static int missing_deps = 0;

static int find_dependency(const char *name) {
    for (int i = 0; i < dep_count; i++) {
        if (kstrcmp(dependencies[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int add_dependency(const char *name, const char *path, bool missing) {
    if (dep_count >= MAX_DEPS)
        return -1;
    if (find_dependency(name) >= 0)
        return -1;  // Already added

    kstrncpy(dependencies[dep_count].name, name, DEP_NAME_SIZE - 1);
    if (path) {
        kstrncpy(dependencies[dep_count].path, path, DEP_PATH_SIZE - 1);
    }
    dependencies[dep_count].missing = missing;
    if (missing) {
        missing_deps++;
    }
    return dep_count++;
}

// Parse LD_PRELOAD and LD_LIBRARY_PATH from environment
static char *get_env_var(char **envp, const char *name) {
    int name_len = kstrlen(name);
    for (char **env = envp; *env; env++) {
        if (kstrncmp(*env, name, name_len) == 0 && (*env)[name_len] == '=') {
            return *env + name_len + 1;
        }
    }
    return NULL;
}

// Search for shared library following dynamic linker order
static int find_library(const char *name, char *fullpath, char **envp) {
    // 1. First check LD_PRELOAD
    char *ld_preload = get_env_var(envp, "LD_PRELOAD");
    if (ld_preload) {
        // LD_PRELOAD can contain multiple libraries separated by spaces or colons
        char preload_copy[1024];
        kstrncpy(preload_copy, ld_preload, sizeof(preload_copy));
        
        char *token = preload_copy;
        char *end;
        while (*token) {
            // Skip whitespace
            while (*token == ' ' || *token == '\t' || *token == ':') token++;
            if (!*token) break;
            
            // Find end of current path
            end = token;
            while (*end && *end != ' ' && *end != '\t' && *end != ':') end++;
            char saved = *end;
            *end = '\0';
            
            // Check if this matches our library name (exact path or basename match)
            const char *basename = kstrrchr(token, '/');
            if (basename) basename++; else basename = token;
            
            if (kstrcmp(basename, name) == 0 || kstrcmp(token, name) == 0) {
                kstrcpy(fullpath, token);
                int fd = kopen(fullpath, O_RDONLY, 0);
                if (fd >= 0) {
                    kclose(fd);
                    return 1;
                }
            }
            
            *end = saved;
            token = end;
        }
    }
    
    // 2. Check if it's an absolute path
    if (name[0] == '/') {
        kstrcpy(fullpath, name);
        int fd = kopen(fullpath, O_RDONLY, 0);
        if (fd >= 0) {
            kclose(fd);
            return 1;
        }
        return 0;
    }
    
    // 3. Check LD_LIBRARY_PATH
    char *ld_library_path = get_env_var(envp, "LD_LIBRARY_PATH");
    if (ld_library_path) {
        char path_copy[1024];
        kstrncpy(path_copy, ld_library_path, sizeof(path_copy) - 1);

        
        char *token = path_copy;
        char *end;
        while (*token) {
            // Skip separators
            while (*token == ':') token++;
            if (!*token) break;
            
            // Find end of current path
            end = token;
            while (*end && *end != ':') end++;
            char saved = *end;
            *end = '\0';
            
            // Try this path
            kstrcpy(fullpath, token);
            if (fullpath[kstrlen(fullpath) - 1] != '/') {
                kstrcat(fullpath, "/");
            }
            kstrcat(fullpath, name);
            
            int fd = kopen(fullpath, O_RDONLY, 0);
            if (fd >= 0) {
                kclose(fd);
                return 1;
            }
            
            *end = saved;
            token = end;
        }
    }
    
    // 4. Standard system paths (from auto-generated libpaths.h)
    
    // Search in standard paths
    for (int i = 0; search_paths[i]; i++) {
        kstrcpy(fullpath, search_paths[i]);
        kstrcat(fullpath, name);
        
        int fd = kopen(fullpath, O_RDONLY, 0);
        if (fd >= 0) {
            kclose(fd);
            return 1;
        }
    }
    return 0;
}

// Process ELF file and find dependencies
static void process_elf(const char *path, int indent, char **envp) {
    char *elf_data;
    long size = read_file(path, &elf_data);
    if (size < 0) {
        if (g_verbose) {
            for (int i = 0; i < indent; i++) print("  ");
            print("[ERROR] Cannot read: ");
            print(path);
            print("\n");
        }
        return;
    }
    
    Elf64_Ehdr *ehdr = (Elf64_Ehdr *)elf_data;
    
    // Verify ELF magic
    if (ehdr->e_ident[EI_MAG0] != ELFMAG0 ||
        ehdr->e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr->e_ident[EI_MAG2] != ELFMAG2 ||
        ehdr->e_ident[EI_MAG3] != ELFMAG3) {
        if (g_verbose) {
            for (int i = 0; i < indent; i++) print("  ");
            print("[ERROR] Not an ELF file: ");
            print(path);
            print("\n");
        }
        return;
    }
    
    // Print the library being processed
    if (g_verbose) {
        for (int i = 0; i < indent; i++) print("  ");
        if (indent > 0) print("=> ");
        
        // Extract just the library name for cleaner output
        const char *libname = kstrrchr(path, '/');
        print(libname ? libname + 1 : path);
        print(" (");
        print(path);
        print(")\n");
    }
    
    // Find program headers
    Elf64_Phdr *phdr = (Elf64_Phdr *)(elf_data + ehdr->e_phoff);
    Elf64_Dyn *dynamic = NULL;
    char *strtab = NULL;
    
    // Find dynamic section
    for (int i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_DYNAMIC) {
            dynamic = (Elf64_Dyn *)(elf_data + phdr[i].p_offset);
        }
    }
    
    if (!dynamic) {
        if (g_verbose) {
            for (int i = 0; i < indent + 1; i++) print("  ");
            print("[INFO] Static executable\n");
        }
        return;
    }
    
    // First pass: find string table
    for (Elf64_Dyn *dyn = dynamic; dyn->d_tag != DT_NULL; dyn++) {
        if (dyn->d_tag == DT_STRTAB) {
            // Convert virtual address to file offset
            for (int i = 0; i < ehdr->e_phnum; i++) {
                if (phdr[i].p_type == PT_LOAD &&
                    dyn->d_un.d_ptr >= phdr[i].p_vaddr &&
                    dyn->d_un.d_ptr < phdr[i].p_vaddr + phdr[i].p_memsz) {
                    strtab = elf_data + phdr[i].p_offset + (dyn->d_un.d_ptr - phdr[i].p_vaddr);
                    break;
                }
            }
            break;
        }
    }
    
    if (!strtab) {
        if (g_verbose) {
            for (int i = 0; i < indent + 1; i++) print("  ");
            print("[ERROR] No string table\n");
        }
        return;
    }
    
    // Second pass: find all dependencies
    for (Elf64_Dyn *dyn = dynamic; dyn->d_tag != DT_NULL; dyn++) {
        if (dyn->d_tag == DT_NEEDED) {
            const char *lib_name = strtab + dyn->d_un.d_val;
            char lib_path[DEP_PATH_SIZE];
            
            // Check if already processed
            if (find_dependency(lib_name) >= 0) {
                if (g_verbose) {
                    for (int i = 0; i < indent + 1; i++) print("  ");
                    print("=> ");
                    print(lib_name);
                    print(" [already listed]\n");
                }
                continue;
            }
            
            // Find library
            if (find_library(lib_name, lib_path, envp)) {
                add_dependency(lib_name, lib_path, false);
                // Recursively process
                process_elf(lib_path, indent + 1, envp);
            } else {
                add_dependency(lib_name, NULL, true);
                if (g_verbose) {
                    for (int i = 0; i < indent + 1; i++) print("  ");
                    print("=> ");
                    print(lib_name);
                    print(" [NOT FOUND]\n");
                }
            }
        }
    }
}

// Get ELF interpreter
static char *get_interpreter(const char *path) {
    static char interp_path[256];
    char *elf_data;
    long size = read_file(path, &elf_data);
    if (size < 0) return NULL;
    
    Elf64_Ehdr *ehdr = (Elf64_Ehdr *)elf_data;
    Elf64_Phdr *phdr = (Elf64_Phdr *)(elf_data + ehdr->e_phoff);
    
    for (int i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_INTERP) {
            kstrcpy(interp_path, elf_data + phdr[i].p_offset);
            return interp_path;
        }
    }
    
    return NULL;
}


// Main program logic
static void _start_main(int argc, char **argv, char **envp) {
    
    if (argc < 2) {
        print("ELF Dispatcher - Analyze dependencies and execute programs\n");
        print("Usage: ");
        if (argv[0] && *argv[0]) {
            // Check if the first few characters are printable
            char *p = argv[0];
            int is_valid = 1;
            for (int i = 0; i < 10 && p[i]; i++) {
                if (p[i] < 0x20 || p[i] > 0x7E) {
                    is_valid = 0;
                    break;
                }
            }
            if (is_valid) {
                print(argv[0]);
            } else {
                print("tdispatch");
            }
        } else {
            print("tdispatch");
        }
        print(" <elf-file> [args...]\n");
        print("\nThis dispatcher will:\n");
        print("  1. Analyze all dependencies (like lddtree)\n");
        print("  2. Report any missing libraries\n");
        print("  3. Execute the program normally\n");
        kexit(1);
    }

    pid = kgetpid();
    
    // Check for verbose mode from environment
    char *verbose_env = get_env_var(envp, "HUGIFIER_VERBOSE");
    if (verbose_env && (verbose_env[0] == '1' || verbose_env[0] == 't' || verbose_env[0] == 'T')) {
        g_verbose = 1;  // Set global verbose flag in common.c
    }
    
    // Dispatcher header (only in verbose mode)
    if (g_verbose) {
        print("\n╔══════════════════════════════════════╗\n");
        print("║        ELF Dispatcher v1.0           ║\n");
        print("╚══════════════════════════════════════╝\n\n");
        
        print("[*] Target: ");
        print(argv[1]);
        print("\n");
    }
    
    // Check if file exists
    int fd = kopen(argv[1], O_RDONLY, 0);
    if (fd < 0) {
        print("[!] Error: Cannot open file\n");
        kexit(1);
    }
    kclose(fd);
    
    // Get interpreter info
    char *interp = get_interpreter(argv[1]);
    if (g_verbose) {
        if (interp) {
            print("[*] Interpreter: ");
            print(interp);
            print("\n");
        } else {
            print("[*] Type: Static executable\n");
        }
    }
    
    // Analyze dependencies
    if (g_verbose) {
        print("\n[*] Dependency tree:\n");
    }
    process_elf(argv[1], 0, envp);
    
    if (g_verbose) {
        print("\n[*] Summary:\n");
        print("    Total dependencies: ");
        print_num(dep_count);
        print("\n");
        
        if (missing_deps > 0) {
            print("    Missing libraries: ");
            print_num(missing_deps);
            print(" [WARNING]\n");
            print("\n[!] Missing libraries:\n");
            for (int i = 0; i < dep_count; i++) {
                if (dependencies[i].missing) {
                    print("    - ");
                    print(dependencies[i].name);
                    print("\n");
                }
            }
        } else {
            print("    Status: All dependencies found [OK]\n");
        }
    } else if (missing_deps > 0) {
        // In non-verbose mode, still warn about missing dependencies
        print("[WARNING] Missing ");
        print_num(missing_deps);
        print(" dependencies. Use HUGIFIER_VERBOSE=1 for details.\n");
    }
    
    // Dispatcher actions
    if (g_verbose) {
        print("\n[*] Dispatcher actions:\n");
        print("    - Dependency analysis complete\n");
    }
    
    // Execute the program
    if (g_verbose) {
        print("\n[*] Executing program...\n");
        print("════════════════════════════════════════\n\n");
    }

    // Clean up memory-mapped files before executing
    cleanup_file_pool();
    
    // Execute the original program
    // The system's dynamic linker will handle everything
    kexecve(argv[1], argv + 1, envp);
    
    // If we get here, execve failed
    print("\n[!] Error: Failed to execute program\n");
    kexit(1);
}

// Entry points
#ifdef __x86_64__
void __attribute__((naked)) _start() {
    // Get arguments from stack
    long *sp;
    __asm__ volatile ("mov %%rsp, %0" : "=r"(sp));
    
    int argc = *sp;
    char **argv = (char **)(sp + 1);
    char **envp = argv + argc + 1;
    
    _start_main(argc, argv, envp);
}
#elif defined(__aarch64__)
// Assembly entry point for ARM64
__asm__(
    ".global _start\n"
    "_start:\n"
    "    ldr x0, [sp]\n"          // Load argc
    "    add x1, sp, #8\n"        // Calculate argv pointer
    "    b _start_c\n"            // Branch to C code
);

void _start_c(long argc, char **argv) {
    // Calculate envp
    char **envp = argv + argc + 1;
    _start_main(argc, argv, envp);
}
#else
#error "Architecture not supported"
#endif

#pragma once

#define _GNU_SOURCE
#include <sys/syscall.h>
#include <linux/mman.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>

//#define __always_inline inline __attribute__((always_inline))

// HUGE_PAGE_SIZE is now defined in common.h

#ifdef __x86_64__
static __always_inline long ksyscall(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile(
        "syscall"
        : "=a" (ret)
        : "a" (nr),    /* syscall number in rax */
          "D" (a1),    /* arg1 in rdi */
          "S" (a2),    /* arg2 in rsi */
          "d" (a3),    /* arg3 in rdx */
          "r" (r10),   /* arg4 in r10 */
          "r" (r8),    /* arg5 in r8 */
          "r" (r9)     /* arg6 in r9 */
        : "rcx", "r11", "memory"
    );
    return ret;
}

#elif defined(__aarch64__)
static __always_inline long ksyscall(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    long ret;
    register long x8  __asm__("x8")  = nr;
    register long x0  __asm__("x0")  = a1;
    register long x1  __asm__("x1")  = a2;
    register long x2  __asm__("x2")  = a3;
    register long x3  __asm__("x3")  = a4;
    register long x4  __asm__("x4")  = a5;
    register long x5  __asm__("x5")  = a6;
    __asm__ volatile(
        "svc #0"
        : "=r" (x0)
        : "r" (x8),    /* syscall number in x8 */
          "r" (x0),    /* arg1 in x0 */
          "r" (x1),    /* arg2 in x1 */
          "r" (x2),    /* arg3 in x2 */
          "r" (x3),    /* arg4 in x3 */
          "r" (x4),    /* arg5 in x4 */
          "r" (x5)     /* arg6 in x5 */
        : "memory"
    );
    ret = x0;
    return ret;
}

#else
#error "Architecture not supported"
#endif

static __always_inline long kfadvise64(int fd, off_t offset, off_t len, int advice) {
    return ksyscall(SYS_fadvise64, fd, offset, len, advice, 0, 0);
}

static __always_inline int kmadvise(void *addr, size_t length, int advice) {
    return ksyscall(SYS_madvise, (long)addr, length, advice, 0, 0, 0);
}

static __always_inline void *kmmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    return (void *)ksyscall(SYS_mmap, (long)addr, length, prot, flags, fd, offset);
}

static __always_inline int kmunmap(void *addr, size_t length) {
    return ksyscall(SYS_munmap, (long)addr, length, 0, 0, 0, 0);
}

static __always_inline long kflock(int fd, int operation) {
    return ksyscall(SYS_flock, fd, operation, 0, 0, 0, 0);
}

static __always_inline long kopen(const char *pathname, int flags, mode_t mode) {
    return ksyscall(SYS_openat, AT_FDCWD, (long)pathname, flags, mode, 0, 0);
}

static __always_inline int kclose(int fd) {
    return ksyscall(SYS_close, fd, 0, 0, 0, 0, 0);
}

static __always_inline long kgetpid(void) {
    return ksyscall(SYS_getpid, 0, 0, 0, 0, 0, 0);
}

static __always_inline long kfsync(int fd) {
    return ksyscall(SYS_fsync, fd, 0, 0, 0, 0, 0);
}

static __always_inline long kwrite(int fd, const void *buf, size_t n) {
    return ksyscall(SYS_write, fd, (long)buf, n, 0, 0, 0);
}

static __always_inline long kread(int fd, void *buf, size_t n) {
    return ksyscall(SYS_read, fd, (long)buf, n, 0, 0, 0);
}

static __always_inline long kexecve(const char *filename, char *const argv[], char *const envp[]) {
    return ksyscall(SYS_execve, (long)filename, (long)argv, (long)envp, 0, 0, 0);
}

static __always_inline long kgettid(void) {
    return ksyscall(SYS_gettid, 0, 0, 0, 0, 0, 0);
}

static __always_inline long klseek(int fd, long offset, int whence) {
    return ksyscall(SYS_lseek, fd, offset, whence, 0, 0, 0);
}

static __always_inline long kexit(int status) {
    return ksyscall(SYS_exit, status, 0, 0, 0, 0, 0);
}

// cachestat structures are defined in linux/mman.h
#ifndef SYS_cachestat
#ifdef __aarch64__
#define SYS_cachestat 451
#elif defined(__x86_64__)
#define SYS_cachestat 451
#endif
#endif

static __always_inline int kcachestat(unsigned int fd, 
                          struct cachestat_range *cstat_range,
                          struct cachestat *cstat,
                          unsigned int flags) {
    return ksyscall(SYS_cachestat, fd, (long)cstat_range, (long)cstat, flags, 0, 0);
}

// fault_in* functions have been moved to common.h

static __always_inline ssize_t kreadlink(const char *path, char *buf, size_t bufsiz) {
    return ksyscall(SYS_readlinkat, AT_FDCWD, (long)path, (long)buf, bufsiz, 0, 0);
}

static __always_inline size_t kstrlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return p - s;
}

static __always_inline int kstrcmp(const char *s1, const char *s2) {
    while (*s1 && (*s1 == *s2)) {
        s1++;
        s2++;
    }
    return *(unsigned char*)s1 - *(unsigned char*)s2;
}

static __always_inline int kstrncmp(const char *s1, const char *s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) {
        s1++;
        s2++;
        n--;
    }
    if (n == 0) return 0;
    return *(unsigned char*)s1 - *(unsigned char*)s2;
}

static __always_inline void kstrcpy(char *dst, const char *src) {
    while (*src) {
        *dst++ = *src++;
    }
    *dst = '\0';
}

static __always_inline void kstrncpy(char *dst, const char *src, size_t n) {
    while (n && *src) {
        *dst++ = *src++;
        n--;
    }
    if (n > 0) {
        *dst = '\0'; // Null-terminate if we stopped early
    }
}

static __always_inline void kstrcat(char *dst, const char *src) {
    while (*dst) dst++;
    kstrcpy(dst, src);
}

static __always_inline char *kstrchr(const char *s, int c) {
    while (*s) {
        if (*s == c) return (char *)s;
        s++;
    }
    return NULL;
}

static __always_inline char *kstrrchr(const char *s, int c) {
    char *last = NULL;
    while (*s) {
        if (*s == c) last = (char *)s;
        s++;
    }
    return last;
}

// Output functions
static inline void print(const char *str) {
    kwrite(2, str, kstrlen(str));
}

static inline void print_hex(unsigned long val) {
    char buf[17];
    const char *hex = "0123456789abcdef";
    int i;
    
    for (i = 15; i >= 0; i--) {
        buf[i] = hex[val & 0xf];
        val >>= 4;
    }
    buf[16] = '\0';
    
    print("0x");
    print(buf);
}

extern int kint_to_str(char *buffer, int num);

static inline void print_num(int n) {
    char buf[32];
    kint_to_str(buf, n);
    print(buf);
}

static __always_inline unsigned long round_down(unsigned long value, unsigned long alignment) {
    if (alignment == 0) {
        return value;
    }
    return (value / alignment) * alignment;
}

static __always_inline unsigned long round_up(unsigned long value, unsigned long alignment) {
    if (alignment == 0) {
        return value;
    }
    return ((value + alignment - 1) / alignment) * alignment;
}

static inline unsigned long hex_to_ulong_ex(const char *hex_str, int *chars_processed) {
    unsigned long result = 0;
    char c;
    int count = 0;
    
    if (!hex_str) {
        if (chars_processed) *chars_processed = 0;
        return 0;
    }
    
    while ((c = *hex_str++) != '\0') {
        unsigned int digit_value;
        
        if (c >= '0' && c <= '9') {
            digit_value = c - '0';
        } else if (c >= 'A' && c <= 'F') {
            digit_value = c - 'A' + 10;
        } else if (c >= 'a' && c <= 'f') {
            digit_value = c - 'a' + 10;
        } else {
            break;
        }
        
        if (result > (ULONG_MAX >> 4)) {
            if (chars_processed) *chars_processed = count;
            return ULONG_MAX;
        }
        
        result = (result << 4) | digit_value;
        count++;
    }
    
    if (chars_processed) {
        *chars_processed = count;
    }
    
    return result;
}

// Helper function to convert hex string to unsigned long
static inline unsigned long hex_to_ulong(const char *hex_str) {
    return hex_to_ulong_ex(hex_str, NULL);
}

static inline unsigned long kstrtoull(const char *str, char **endptr, int base) {
    unsigned long result = 0;
    char c;
    
    if (base < 2 || base > 16) {
        if (endptr) *endptr = (char *)str;
        return 0;
    }
    
    while ((c = *str++) != '\0') {
        unsigned int digit_value;
        
        if (c >= '0' && c <= '9') {
            digit_value = c - '0';
        } else if (c >= 'A' && c <= 'Z') {
            digit_value = c - 'A' + 10;
        } else if (c >= 'a' && c <= 'z') {
            digit_value = c - 'a' + 10;
        } else {
            break; // Invalid character
        }
        
        if (digit_value >= (unsigned int)base) {
            break; // Invalid digit for the given base
        }
        
        result = result * base + digit_value;
    }
    
    if (endptr) {
        *endptr = (char *)(str - 1); // Point to the last processed character
    }
    
    return result;
}

// Simple timespec structure for nanosleep
struct ktimespec {
    long tv_sec;   // seconds
    long tv_nsec;  // nanoseconds
};

static __always_inline long knanosleep(const struct ktimespec *req, struct ktimespec *rem) {
    return ksyscall(SYS_nanosleep, (long)req, (long)rem, 0, 0, 0, 0);
}

extern unsigned long find_file_pmd_mapped(int pid, unsigned long target_addr);

// Main program that accesses TLS variables from library
#include <stdio.h>
#include <pthread.h>
#include <dlfcn.h>

// External TLS variables from the library
extern __thread int exported_tls_int;
extern __thread long exported_tls_long;
extern __thread void* exported_tls_ptr;

// Function declarations from library
void print_tls_from_lib();
void modify_tls_from_lib(int val);

// Local TLS variable that references external TLS
__thread int* local_tls_ref = NULL;

void* thread_func(void* arg) {
    int thread_id = *(int*)arg;
    
    // Access external TLS variables - this creates R_AARCH64_TLS_TPREL relocations
    printf("\nThread %d accessing external TLS:\n", thread_id);
    printf("  exported_tls_int: %d\n", exported_tls_int);
    printf("  exported_tls_long: %ld\n", exported_tls_long);
    
    // Modify via direct access
    exported_tls_int = thread_id * 10;
    exported_tls_long = thread_id * 1000L;
    exported_tls_ptr = (void*)(long)(thread_id * 10000);
    
    // Store reference to external TLS
    local_tls_ref = &exported_tls_int;
    
    printf("Thread %d modified values:\n", thread_id);
    printf("  exported_tls_int: %d\n", *local_tls_ref);
    printf("  exported_tls_long: %ld\n", exported_tls_long);
    printf("  exported_tls_ptr: %p\n", exported_tls_ptr);
    
    return NULL;
}

int main() {
    printf("TLS Relocation Test\n");
    printf("===================\n");
    
    // Access external TLS from main thread
    printf("Main thread initial access:\n");
    printf("  exported_tls_int: %d (at %p)\n", exported_tls_int, &exported_tls_int);
    printf("  exported_tls_long: %ld (at %p)\n", exported_tls_long, &exported_tls_long);
    
    // Call library function
    print_tls_from_lib();
    
    // Create threads
    pthread_t threads[2];
    int thread_ids[2] = {1, 2};
    
    for (int i = 0; i < 2; i++) {
        pthread_create(&threads[i], NULL, thread_func, &thread_ids[i]);
    }
    
    for (int i = 0; i < 2; i++) {
        pthread_join(threads[i], NULL);
    }
    
    // Final check from main
    printf("\nMain thread final values:\n");
    printf("  exported_tls_int: %d\n", exported_tls_int);
    printf("  exported_tls_long: %ld\n", exported_tls_long);
    
    return 0;
}
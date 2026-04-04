#include <stdio.h>
#include <pthread.h>
#include <stdlib.h>

// Thread-local storage variables
__thread int tls_int = 42;
__thread char tls_char = 'A';
__thread double tls_double = 3.14159;
__thread struct {
    int x;
    int y;
} tls_struct = {100, 200};

// Thread-local array
__thread int tls_array[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};

// Function that uses TLS
void* thread_func(void* arg) {
    int thread_id = *(int*)arg;
    
    // Modify TLS values based on thread ID
    tls_int = 100 + thread_id;
    tls_char = 'A' + thread_id;
    tls_double = 3.14 * thread_id;
    tls_struct.x = 1000 * thread_id;
    tls_struct.y = 2000 * thread_id;
    
    // Modify array
    for (int i = 0; i < 10; i++) {
        tls_array[i] = thread_id * 10 + i;
    }
    
    // Print TLS values
    printf("Thread %d: tls_int=%d, tls_char=%c, tls_double=%.2f\n", 
           thread_id, tls_int, tls_char, tls_double);
    printf("Thread %d: tls_struct=(%d, %d)\n", 
           thread_id, tls_struct.x, tls_struct.y);
    printf("Thread %d: tls_array[0]=%d, tls_array[9]=%d\n", 
           thread_id, tls_array[0], tls_array[9]);
    
    return NULL;
}

// Test TLS with dynamic allocation
__thread void* tls_dynamic_ptr = NULL;

void test_dynamic_tls(int value) {
    if (tls_dynamic_ptr == NULL) {
        tls_dynamic_ptr = malloc(sizeof(int));
    }
    *(int*)tls_dynamic_ptr = value;
    printf("Dynamic TLS value: %d\n", *(int*)tls_dynamic_ptr);
}

// Function with static TLS
void test_static_tls() {
    static __thread int static_tls = 999;
    static_tls++;
    printf("Static TLS value: %d\n", static_tls);
}

int main() {
    const int num_threads = 3;
    pthread_t threads[num_threads];
    int thread_ids[num_threads];
    
    printf("Testing Thread-Local Storage (TLS)\n");
    printf("==================================\n\n");
    
    // Test main thread TLS
    printf("Main thread initial values:\n");
    printf("tls_int=%d, tls_char=%c, tls_double=%.2f\n", 
           tls_int, tls_char, tls_double);
    printf("tls_struct=(%d, %d)\n", tls_struct.x, tls_struct.y);
    
    // Test dynamic TLS
    printf("\nTesting dynamic TLS:\n");
    test_dynamic_tls(777);
    
    // Test static TLS
    printf("\nTesting static TLS:\n");
    test_static_tls();
    test_static_tls();
    
    // Create threads
    printf("\nCreating %d threads...\n\n", num_threads);
    for (int i = 0; i < num_threads; i++) {
        thread_ids[i] = i + 1;
        if (pthread_create(&threads[i], NULL, thread_func, &thread_ids[i]) != 0) {
            perror("pthread_create");
            return 1;
        }
    }
    
    // Wait for threads to complete
    for (int i = 0; i < num_threads; i++) {
        pthread_join(threads[i], NULL);
    }
    
    // Check main thread values again (should be unchanged)
    printf("\nMain thread final values:\n");
    printf("tls_int=%d, tls_char=%c, tls_double=%.2f\n", 
           tls_int, tls_char, tls_double);
    printf("tls_struct=(%d, %d)\n", tls_struct.x, tls_struct.y);
    
    // Clean up dynamic TLS
    if (tls_dynamic_ptr) {
        free(tls_dynamic_ptr);
    }
    
    printf("\nTLS test completed successfully!\n");
    return 0;
}
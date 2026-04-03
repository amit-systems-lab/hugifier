// Library that defines TLS variables
#include <stdio.h>

// Export TLS variables that will be accessed from main program
__thread int exported_tls_int = 0x40;
__thread long exported_tls_long = 0x8080;
__thread void* exported_tls_ptr = NULL;

// Function to print TLS values
void print_tls_from_lib() {
    printf("Library TLS values:\n");
    printf("  exported_tls_int: %d (at %p)\n", exported_tls_int, &exported_tls_int);
    printf("  exported_tls_long: %ld (at %p)\n", exported_tls_long, &exported_tls_long);
    printf("  exported_tls_ptr: %p (at %p)\n", exported_tls_ptr, &exported_tls_ptr);
}

// Function to modify TLS values
void modify_tls_from_lib(int val) {
    exported_tls_int = val;
    exported_tls_long = val * 100L;
    exported_tls_ptr = (void*)(long)val;
}
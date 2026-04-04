// Test program that generates TLSDESC relocations
// Compile with: gcc -O2 -fpic -mtls-dialect=desc -shared test_tlsdesc.c -o libtlsdesc.so

#include <stdio.h>

// Force TLS descriptor model with attribute
__thread __attribute__((tls_model("global-dynamic"))) int tlsdesc_var1 = 100;
__thread __attribute__((tls_model("global-dynamic"))) long tlsdesc_var2 = 200;
__thread __attribute__((tls_model("global-dynamic"))) void* tlsdesc_ptr = NULL;

// Function that accesses TLS variables - will generate TLSDESC relocations
void access_tls_desc() {
    printf("TLSDESC variables:\n");
    printf("  tlsdesc_var1 = %d\n", tlsdesc_var1);
    printf("  tlsdesc_var2 = %ld\n", tlsdesc_var2);
    printf("  tlsdesc_ptr = %p\n", tlsdesc_ptr);
    
    // Modify them
    tlsdesc_var1 += 10;
    tlsdesc_var2 += 20;
    tlsdesc_ptr = &tlsdesc_var1;
}

// Export function to ensure it's not optimized away
__attribute__((visibility("default")))
void test_tlsdesc() {
    access_tls_desc();
}
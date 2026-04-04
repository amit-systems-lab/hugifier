#include <stdio.h>
#include <pthread.h>

// Various TLS variables with different offsets
__thread int tls_var1 = 42;
__thread char tls_var2 = 'X';
__thread long tls_var3 = 0x1234567890ABCDEF;
__thread struct {
    int a;
    int b;
} tls_struct = {10, 20};

// Ensure these symbols are exported
void* get_tls_addresses() {
    printf("TLS variable addresses (offsets):\n");
    printf("  tls_var1: %p\n", &tls_var1);
    printf("  tls_var2: %p\n", &tls_var2);
    printf("  tls_var3: %p\n", &tls_var3);
    printf("  tls_struct: %p\n", &tls_struct);
    return NULL;
}

int main() {
    get_tls_addresses();
    return 0;
}
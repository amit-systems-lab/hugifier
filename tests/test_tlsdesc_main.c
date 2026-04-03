#include <stdio.h>
#include <dlfcn.h>

int main() {
    void *handle = dlopen("./libtlsdesc_huge.so", RTLD_NOW);
    if (!handle) {
        fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 1;
    }
    
    void (*test_fn)(void) = dlsym(handle, "test_tlsdesc");
    if (!test_fn) {
        fprintf(stderr, "dlsym failed: %s\n", dlerror());
        return 1;
    }
    
    printf("Calling TLSDESC function...\n");
    test_fn();
    
    dlclose(handle);
    printf("TLSDESC test completed successfully!\n");
    return 0;
}

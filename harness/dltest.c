#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        void *h = dlopen(argv[i], RTLD_NOW);
        if (h)
            printf("OK   %s -> %p\n", argv[i], h);
        else
            printf("FAIL %s -> %s\n", argv[i], dlerror());
    }
    return 0;
}

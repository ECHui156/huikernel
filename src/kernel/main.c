#include "arch/mod.h"
#include "lib/mod.h"

volatile static int started = 0;

int main()
{
    int cpuid = mycpuid();

    if (cpuid == 0)
    {
        print_init();
        printf("cpu %d is booting!\n", cpuid);
        __sync_synchronize();
        started = 1;
    }
    else
    {
        while (started == 0)
            ;
        __sync_synchronize();
        printf("cpu %d is booting!\n", cpuid);
    }

    while (1)
        ;
}
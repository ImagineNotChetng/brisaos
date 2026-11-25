#include <stdio.h>
#include <unistd.h>

int main(void) {
    printf("\n");
    printf("========================================\n");
    printf("   Custom OS - Boot Successful!         \n");
    printf("   Running our own /init as PID %d      \n", getpid());
    printf("========================================\n");
    printf("\n");
    printf("System is alive. Waiting safely...\n");
    fflush(stdout);

    /*
     * PID 1 must never exit; otherwise the Linux kernel triggers a panic.
     * For now, we keep it alive in an idle loop that consumes ~0% CPU.
     */
    while (1)
    {
        sleep(1);
    }

    return 0;
    
}
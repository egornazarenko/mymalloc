/* Тесты отладочной сборки (-DMM_DEBUG): use-after-free и двойное освобождение в кэше. */
#include "mymalloc.h"
#include "test_util.h"
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int aborts(void (*fn)(void))
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) { close(2); fn(); _exit(0); }
    int st; waitpid(pid, &st, 0);
    return WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT;
}

static void use_after_free(void)
{
    char *p = mm_malloc(100);
    mm_free(p);
    p[50] = 1;                    /* запись в освобождённый блок */
    (void)mm_malloc(100);         /* при следующей выдаче этого блока - обнаружение */
}
static void double_free_nonadjacent(void)
{
    void *p = mm_malloc(32), *q = mm_malloc(32);
    mm_free(p); mm_free(q); mm_free(p);
}
static void bad_interior_pointer(void)
{
    char *p = mm_malloc(100);
    mm_free(p + 8);               /* указатель не на начало блока */
}

int main(void)
{
    char *p = mm_malloc(100);
    CHECK(((unsigned char *)p)[50] == 0xDD);     /* свежая память заполнена 0xDD */
    char *z = mm_calloc(100, 1);
    CHECK(((unsigned char *)z)[50] == 0);        /* calloc всё равно обнуляет */
    mm_free(p); mm_free(z);

    CHECK(aborts(use_after_free));          puts("use-after-free detected");
    CHECK(aborts(double_free_nonadjacent)); puts("double free (tcache) detected");
    CHECK(aborts(bad_interior_pointer));    puts("interior pointer detected");
    return 0;
}

/* Проверка, что ошибки программы обнаруживаются: ожидаем аварийное завершение (SIGABRT). */
#include "mymalloc.h"
#include "test_util.h"
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static int aborts(void (*fn)(void))
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        close(2);                       /* не засорять вывод сообщением об ошибке */
        fn();
        _exit(0);                       /* дошли досюда - ошибка не обнаружена */
    }
    int st; waitpid(pid, &st, 0);
    return WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT;
}

static void double_free_small(void) { void *p = mm_malloc(64); mm_free(p); mm_free(p); }
static void invalid_pointer(void)
{
    static char fake[1 << 17] __attribute__((aligned(65536)));
    mm_free(fake + 100);
}
static void double_free_interleaved(void)
{
    /* Двойное освобождение не подряд: ловится при сбросе кэша в центральную кучу. */
    void *p = mm_malloc(64), *q = mm_malloc(64);
    mm_free(p); mm_free(q); mm_free(p);
    for (int i = 0; i < 100000; i++) mm_free(mm_malloc(64 + (i % 10) * 16));
    void *junk[1000];
    for (int i = 0; i < 1000; i++) junk[i] = mm_malloc(64);
    for (int i = 0; i < 1000; i++) mm_free(junk[i]);
}

int main(void)
{
    CHECK(aborts(double_free_small));
    puts("double free (adjacent) detected");
    CHECK(aborts(invalid_pointer));
    puts("invalid pointer detected");
    CHECK(aborts(double_free_interleaved));
    puts("double free (interleaved) detected");
    return 0;
}

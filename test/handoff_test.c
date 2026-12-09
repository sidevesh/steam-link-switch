#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "app/handoff.h"

static int g_fail;
#define CHECK(label, c) do { if (c) printf("ok   %s\n", label); else { printf("FAIL %s (line %d)\n", label, __LINE__); g_fail++; } } while (0)
static volatile int g_returned = -100;

static void *menu(void *arg) {
    (void)arg;
    const char *args[] = { "--server", "10.0.0.2:27036", "--appid", "42" };
    g_returned = handoff_request(4, args, 3);
    return NULL;
}

int main(void) {
    StreamRequest r;
    CHECK("nothing waiting at first", !handoff_take(&r));
    for (int round = 0; round < 3; round++) {
        pthread_t t;
        g_returned = -100;
        pthread_create(&t, NULL, menu, NULL);
        while (!handoff_take(&r)) usleep(1000);
        CHECK("request carries argv[0] and the arguments", r.argc == 5 && !strcmp(r.argv[0], "steamlink") && !strcmp(r.argv[2], "10.0.0.2:27036") && !r.argv[5] && r.flags == 3);
        usleep(20000);
        CHECK("menu stays blocked while streaming", g_returned == -100);
        CHECK("not handed out twice", !handoff_take(&(StreamRequest){ 0 }));
        handoff_finish(7 + round);
        pthread_join(t, NULL);
        CHECK("menu gets the result", g_returned == 7 + round);
        handoff_release(&r);
    }
    printf("hand-off: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail != 0;
}

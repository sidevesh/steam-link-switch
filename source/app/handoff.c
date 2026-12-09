#include "handoff.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_changed = PTHREAD_COND_INITIALIZER;
static enum { IDLE, WAITING, RUNNING, DONE } g_state;
static StreamRequest g_request;
static int g_result;

static bool add(StreamRequest *r, const char *s) {
    if (r->argc >= HANDOFF_MAX_ARGS) return false;
    if (!(r->argv[r->argc] = strdup(s ? s : ""))) return false;
    r->argc++;
    return true;
}

void handoff_release(StreamRequest *r) {
    for (int i = 0; i < r->argc; i++) free(r->argv[i]);
    memset(r, 0, sizeof *r);
}

int handoff_request(int argc, const char *const *argv, int flags) {
    pthread_mutex_lock(&g_lock);
    while (g_state != IDLE) pthread_cond_wait(&g_changed, &g_lock);
    handoff_release(&g_request);
    add(&g_request, "steamlink"); // argv[0], as SDL's activity supplies it
    for (int i = 0; i < argc; i++) add(&g_request, argv[i]);
    g_request.flags = flags;
    g_state = WAITING;
    pthread_cond_broadcast(&g_changed);
    while (g_state != DONE) pthread_cond_wait(&g_changed, &g_lock);
    const int result = g_result;
    g_state = IDLE;
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
    return result;
}

bool handoff_take(StreamRequest *out) {
    pthread_mutex_lock(&g_lock);
    const bool have = g_state == WAITING;
    if (have) {
        *out = g_request; // ownership of the strings moves to the caller
        memset(&g_request, 0, sizeof g_request);
        g_state = RUNNING;
    }
    pthread_mutex_unlock(&g_lock);
    return have;
}

void handoff_finish(int result) {
    pthread_mutex_lock(&g_lock);
    if (g_state == RUNNING) {
        g_result = result;
        g_state = DONE;
        pthread_cond_broadcast(&g_changed);
    }
    pthread_mutex_unlock(&g_lock);
}

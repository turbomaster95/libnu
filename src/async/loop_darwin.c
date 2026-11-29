#include <nu.h>
#include <intnu.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/event.h>
#include <sys/time.h>

#define MAX_EVENTS 64

static int timer_ident_counter = 0;

nu_loop_t* nu_loop_create(nu_mm_t *mm) {
    if (!mm) return NULL;
    nu_loop_t *loop = nu_alloc(mm, sizeof(nu_loop_t));
    if (!loop) return NULL;

    loop->epoll_fd = kqueue();
    if (loop->epoll_fd < 0) {
        nu_free(mm, loop);
        return NULL;
    }

    loop->inotify_fd = -1;

    loop->items_map = nu_map_create(mm, 16);
    if (!loop->items_map) {
        close(loop->epoll_fd);
        nu_free(mm, loop);
        return NULL;
    }

    return loop;
}

void nu_loop_destroy(nu_loop_t *loop) {
    if (!loop) return;
    if (loop->epoll_fd >= 0) close(loop->epoll_fd);
    if (loop->inotify_fd >= 0) close(loop->inotify_fd);

    nu_map_destroy(loop->items_map);
    nu_mm_t *mm = loop->mm;
    nu_free(mm, loop);
}

bool nu_loop_add_fd(nu_loop_t *loop, int fd, nu_event_cb cb, void *data) {
    if (!loop) return false;
    nu_loop_item_t *item = nu_alloc(loop->mm, sizeof(nu_loop_item_t));
    if (!item) return false;

    item->fd = fd;
    item->cb = cb;
    item->data = data;
    item->is_inotify = false;

    struct kevent ev;
    EV_SET(&ev, (uintptr_t)fd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, item);
    if (kevent(loop->epoll_fd, &ev, 1, NULL, 0, NULL) < 0) {
        nu_free(loop->mm, item);
        return false;
    }

    char key[32];
    nu_snprintf(key, sizeof(key), "%d", fd);
    nu_map_set(loop->items_map, key, item);
    return true;
}

bool nu_loop_add_timer(nu_loop_t *loop, int ms, nu_event_cb cb, void *data) {
    if (!loop) return false;
    nu_loop_item_t *item = nu_alloc(loop->mm, sizeof(nu_loop_item_t));
    if (!item) return false;

    item->fd = -1;
    item->cb = cb;
    item->data = data;
    item->is_inotify = false;

    int ident = ++timer_ident_counter;

    struct kevent ev;
    EV_SET(&ev, (uintptr_t)ident, EVFILT_TIMER, EV_ADD | EV_ONESHOT, 0, ms, item);
    if (kevent(loop->epoll_fd, &ev, 1, NULL, 0, NULL) < 0) {
        nu_free(loop->mm, item);
        return false;
    }

    char key[32];
    nu_snprintf(key, sizeof(key), "timer_%d", ident);
    nu_map_set(loop->items_map, key, item);
    return true;
}

bool nu_loop_add_watch(nu_loop_t *loop, const char *path, nu_event_cb cb, void *data) {
    if (!loop) return false;

    int fd = open(path, O_EVTONLY);
    if (fd < 0) return false;

    nu_loop_item_t *item = nu_alloc(loop->mm, sizeof(nu_loop_item_t));
    if (!item) {
        close(fd);
        return false;
    }

    item->fd = fd;
    item->cb = cb;
    item->data = data;
    item->is_inotify = true;

    struct kevent ev;
    EV_SET(&ev, (uintptr_t)fd, EVFILT_VNODE,
           EV_ADD | EV_CLEAR,
           NOTE_WRITE | NOTE_DELETE | NOTE_RENAME | NOTE_ATTRIB,
           0, item);
    if (kevent(loop->epoll_fd, &ev, 1, NULL, 0, NULL) < 0) {
        close(fd);
        nu_free(loop->mm, item);
        return false;
    }

    char key[32];
    nu_snprintf(key, sizeof(key), "vnode_%d", fd);
    nu_map_set(loop->items_map, key, item);
    return true;
}

bool nu_loop_run(nu_loop_t *loop) {
    struct kevent events[MAX_EVENTS];

    while (1) {
        int n = kevent(loop->epoll_fd, NULL, 0, events, MAX_EVENTS, NULL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }

        for (int i = 0; i < n; i++) {
            nu_loop_item_t *item = (nu_loop_item_t *)events[i].udata;
            if (!item || !item->cb) continue;

            if (item->is_inotify) {
                item->cb(item->fd, item->data);
            } else if (events[i].filter == EVFILT_TIMER) {
                item->cb(-1, item->data);
            } else {
                item->cb(item->fd, item->data);
            }
        }
    }
    return true;
}

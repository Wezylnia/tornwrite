#ifndef FLASHKV_LOCK_PORT_H
#define FLASHKV_LOCK_PORT_H

/* A mutual-exclusion lock that the caller supplies for a store whose readers run in other tasks.
 * acquire returns when the calling task holds the lock, and release gives it up. The engine never
 * acquires the lock while it holds it, so the lock need not be recursive. The engine calls no
 * flash function while it holds the lock. context is passed to both functions unchanged. */
struct fkv_lock_port {
    void *context;
    void (*acquire)(void *context);
    void (*release)(void *context);
};

#endif

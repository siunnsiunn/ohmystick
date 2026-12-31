#pragma once
// Mutexes that notice a task waiting for itself. sem_boot++ is a restart: every mutex is free again.
extern int sem_boot;
typedef struct { int held_in; } StaticSemaphore_t, *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { b->held_in = 0; return b; }
void sem_deadlock(void);
static inline int xSemaphoreTake(SemaphoreHandle_t s, unsigned t) { (void)t; if (s->held_in == sem_boot) sem_deadlock(); s->held_in = sem_boot; return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { s->held_in = 0; return 1; }

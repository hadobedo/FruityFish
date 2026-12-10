// inject.h - start an ELF payload on a new thread in another process. GPL-3.0-or-later (see inject.c).
#pragma once
#include <stdint.h>
#include <sys/types.h>
pid_t inj_find(const char *comm);                                   // pid of the process named comm, -1 if none
int   inj_run(pid_t pid, const uint8_t *elf, void (*log)(const char *fmt, ...));   // 0: its main runs on a new thread

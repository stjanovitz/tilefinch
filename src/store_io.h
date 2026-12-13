#ifndef TILEFINCH_STORE_IO_H
#define TILEFINCH_STORE_IO_H

/* Only named storage operations go through this adapter. The ordinary
   stream parsers and transactional commit protocol are shared unchanged. */
#ifdef TILEFINCH_LIBRARY
#include <stdio.h>
#include <sys/stat.h>
#include <dirent.h>

typedef struct StoreDirectory StoreDirectory;
FILE *store_open(const char *path, const char *mode);
int store_stat(const char *path, struct stat *status);
int store_mkdir(const char *path, int mode);
int store_remove(const char *path);
int store_unlink(const char *path);
int store_rmdir(const char *path);
int store_rename(const char *from, const char *to);
StoreDirectory *store_opendir(const char *path);
struct dirent *store_readdir(StoreDirectory *d);
void store_closedir(StoreDirectory *d);
#else
#define store_open fopen
#define store_stat stat
#define store_mkdir mkdir
#define store_remove remove
#define store_unlink unlink
#define store_rmdir rmdir
#define store_rename rename
#define StoreDirectory DIR
#define store_opendir opendir
#define store_readdir readdir
#define store_closedir closedir
#endif
#endif

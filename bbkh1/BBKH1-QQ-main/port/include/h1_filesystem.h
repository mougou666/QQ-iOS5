#ifndef H1_FILESYSTEM_H
#include "h1_types.h"
#define H1_FILESYSTEM_H
typedef void h1_file;
#define H1_SEEK_SET 0
#define H1_SEEK_CUR 1
#define H1_SEEK_END 2
h1_file *h1_fopen(const char *path,const char *mode);
int h1_fclose(h1_file *file);
h1_size_t h1_fread(void *buffer,h1_size_t size,h1_size_t count,h1_file *file);
h1_size_t h1_fwrite(const void *buffer,h1_size_t size,h1_size_t count,h1_file *file);
int h1_fseek(h1_file *file,int offset,int whence);
int h1_ftell(h1_file *file);
int h1_remove(const char *path);
int h1_mkdir(const char *path);
int h1_rename(const char *old_path,const char *new_path);
#endif

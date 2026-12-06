#ifndef H1_RUNTIME_H
#define H1_RUNTIME_H
#include "h1_types.h"
#define H1_RUNTIME_GUI_TABLE_SLOT 0x83C00004u
#define H1_RUNTIME_FS_TABLE_SLOT  0x83C00008u
#define H1_RUNTIME_SYS_TABLE_SLOT 0x83C0000Cu
#define H1_RUNTIME_MEM_TABLE_SLOT 0x83C00010u
#define H1_RUNTIME_RES_TABLE_SLOT 0x83C00014u
void *h1_host_table(h1_u32 slot);
static inline void *h1_runtime_table(h1_u32 slot){ return h1_host_table(slot); }
void *h1_host_entry(void *table,h1_u32 offset);
static inline void *h1_runtime_entry(void *table,h1_u32 offset)
{ return h1_host_entry(table,offset); }
#endif

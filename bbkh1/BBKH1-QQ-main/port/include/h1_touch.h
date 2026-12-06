#ifndef H1_TOUCH_H
#define H1_TOUCH_H
#include "h1_types.h"
int h1_host_touch(h1_u16 *x,h1_u16 *y);
static inline int h1_touch_position(h1_u16 *x,h1_u16 *y){ return h1_host_touch(x,y); }
#endif

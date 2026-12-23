/* rt_pickups.h: the Stinger pickup's turning (stinger.cpp), for the loader of model files. */
#ifndef RT_PICKUPS_H
#define RT_PICKUPS_H
#include <stdint.h>
/* a file is loaded: forgets the nodes of the last one */
void rt_stinger_new_file(void);
/* a node of it, once all its pointers are right */
void rt_stinger_node(uint32_t *n);
int rt_stinger_darts(void);
#endif

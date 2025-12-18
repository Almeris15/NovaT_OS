#ifndef _GDT_H
#define _GDT_H

/* Initialize and load the GDT with kernel and user segments */
void gdt_install(void);

#endif

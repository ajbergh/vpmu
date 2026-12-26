// license:BSD-3-Clause

#ifndef INC_SPIKE3
#define INC_SPIKE3

/* The Spike 3 CPU as PinMAME's CPU interface sees it (src/cpuintrf.c): it runs the game program
   in src/spike3 for the cycles PinMAME hands it, on its own bus - the debugger's memory views
   show nothing */

extern int spike3cpu_ICount;

void spike3cpu_init(void);
void spike3cpu_reset(void *param);
void spike3cpu_exit(void);
int spike3cpu_execute(int cycles);
unsigned spike3cpu_get_context(void *dst);
void spike3cpu_set_context(void *src);
unsigned spike3cpu_get_reg(int regnum);
void spike3cpu_set_reg(int regnum, unsigned val);
void spike3cpu_set_irq_line(int irqline, int state);
void spike3cpu_set_irq_callback(int (*callback)(int irqline));
const char *spike3cpu_info(void *context, int regnum);
unsigned spike3cpu_dasm(char *buffer, unsigned pc);

#endif

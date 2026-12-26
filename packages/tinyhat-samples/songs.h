#include <stdint.h>
#include <stdio.h>

void put32(unsigned char* p, uint32_t v);
void imps(unsigned char* h, const char* file, const char* name, uint32_t len, int loop, uint32_t speed, int vol);
void keepsample(const char* file, const char* name, const signed char* data, uint32_t len, int loop, uint32_t speed);
int savesongs(const char* dir);

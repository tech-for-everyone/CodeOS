/* RISC-V 64 portable string functions (no x86 inline asm). */
#include "../kernel/string.h"
#include "../kernel/types.h"
#include "../kernel/kprintf.h"

uintptr_t __stack_chk_guard = 0xDEADBEEFCAFEBABE;

__attribute__((noreturn)) void __stack_chk_fail(void) {
    kprintf("*** STACK SMASHED ***\n");
    for (;;) { __asm__ volatile("wfi" ::: "memory"); }
}

void *memset(void *ptr, int val, size_t n) {
    unsigned char *p = (unsigned char *)ptr;
    unsigned char v = (unsigned char)val;
    for (size_t i = 0; i < n; i++) p[i] = v;
    return ptr;
}
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst; const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}
void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst; const unsigned char *s = (const unsigned char *)src;
    if ((uintptr_t)d <= (uintptr_t)s) { for (size_t i = 0; i < n; i++) d[i] = s[i]; }
    else { for (size_t i = n; i > 0; i--) d[i-1] = s[i-1]; }
    return dst;
}
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return (void*)0;
}
int memcmp(const void *s1, const void *s2, size_t n) {
    const unsigned char *a = (const unsigned char *)s1; const unsigned char *b = (const unsigned char *)s2;
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return (int)a[i] - (int)b[i];
    return 0;
}
size_t strlen(const char *s) { size_t l=0; if(!s) return 0; while(s[l]) l++; return l; }
int strcmp(const char *a, const char *b) {
    if (a==b) return 0; if(!a) return -1; if(!b) return 1;
    while(*a && *a==*b){a++;b++;} return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    if (n==0) return 0; if(a==b) return 0; if(!a) return -1; if(!b) return 1;
    for(size_t i=0;i<n;i++){ if(a[i]!=b[i]) return (unsigned char)a[i]-(unsigned char)b[i]; if(!a[i]) return 0; }
    return 0;
}
char *strcpy(char *dst, const char *src) { if(!dst||!src) return dst; char *o=dst; while((*dst++=*src++)); return o; }
char *strcat(char *dst, const char *src) { if(!dst||!src) return dst; char *o=dst; while(*dst) dst++; while((*dst++=*src++)); return o; }
char *strchr(const char *s, int c) { if(!s) return 0; while(*s){ if(*s==c) return (char*)s; s++; } return 0; }
char *strstr(const char *haystack, const char *needle) {
    if(!haystack||!needle) return 0; if(!*needle) return (char*)haystack;
    for(;*haystack;haystack++){ const char *h=haystack,*n=needle; while(*h&&*n&&*h==*n){h++;n++;} if(!*n) return (char*)haystack; }
    return 0;
}

int strncpy_safe(char *dst, const char *src, size_t dstsize) {
    if (!dst || dstsize == 0) return 0;
    if (!src) { dst[0] = 0; return 0; }
    size_t i = 0;
    for (; i + 1 < dstsize && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
    while (src[i]) i++;
    return (int)i;
}

static void sn_putc(char *buf, size_t size, size_t *pos, char c) {
    if (*pos + 1 < size) buf[*pos] = c;
    (*pos)++;
}
static void sn_puts(char *buf, size_t size, size_t *pos, const char *s) {
    if (!s) s = "(null)";
    while (*s) sn_putc(buf,size,pos,*s++);
}
static void sn_putu(char *buf,size_t size,size_t *pos, uint64_t v, unsigned base, int upper){
    char tmp[32]; int i=0; if(v==0) tmp[i++]='0';
    while(v && i<32){ unsigned d=(unsigned)(v%base); tmp[i++]= (char)(d<10?'0'+d:(upper?'A':'a')+(d-10)); v/=base; }
    while(i--) sn_putc(buf,size,pos,tmp[i]);
}
static void sn_puti(char *buf,size_t size,size_t *pos, int64_t v){
    if(v<0){ sn_putc(buf,size,pos,'-'); sn_putu(buf,size,pos,(uint64_t)(-v),10,0); }
    else sn_putu(buf,size,pos,(uint64_t)v,10,0);
}

int vsnprintf(char *buf, size_t size, const char *fmt, __builtin_va_list ap) {
    size_t pos = 0;
    if (!fmt) fmt = "(null)";
    for (size_t i=0; fmt[i]; i++) {
        if (fmt[i] != '%') { sn_putc(buf,size,&pos,fmt[i]); continue; }
        i++;
        int is_long = 0;
        if (fmt[i]=='l') { is_long=1; i++; if(fmt[i]=='l') i++; }
        char spec = fmt[i];
        switch(spec){
            case 's': sn_puts(buf,size,&pos,__builtin_va_arg(ap,const char*)); break;
            case 'c': sn_putc(buf,size,&pos,(char)__builtin_va_arg(ap,int)); break;
            case 'd': case 'i': if(is_long) sn_puti(buf,size,&pos,__builtin_va_arg(ap,long)); else sn_puti(buf,size,&pos,__builtin_va_arg(ap,int)); break;
            case 'u': if(is_long) sn_putu(buf,size,&pos,__builtin_va_arg(ap,unsigned long),10,0); else sn_putu(buf,size,&pos,__builtin_va_arg(ap,unsigned int),10,0); break;
            case 'x': if(is_long) sn_putu(buf,size,&pos,__builtin_va_arg(ap,unsigned long),16,0); else sn_putu(buf,size,&pos,__builtin_va_arg(ap,unsigned int),16,0); break;
            case 'X': if(is_long) sn_putu(buf,size,&pos,__builtin_va_arg(ap,unsigned long),16,1); else sn_putu(buf,size,&pos,__builtin_va_arg(ap,unsigned int),16,1); break;
            case 'p': sn_puts(buf,size,&pos,"0x"); sn_putu(buf,size,&pos,(uint64_t)(uintptr_t)__builtin_va_arg(ap,void*),16,0); break;
            case '%': sn_putc(buf,size,&pos,'%'); break;
            case 0: i--; break;
            default: sn_putc(buf,size,&pos,'%'); sn_putc(buf,size,&pos,spec); break;
        }
    }
    if (size > 0) buf[(pos < size) ? pos : (size-1)] = 0;
    return (int)pos;
}
int snprintf(char *buf, size_t size, const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = vsnprintf(buf,size,fmt,ap); __builtin_va_end(ap); return n;
}
int sprintf(char *buf, const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    int n = vsnprintf(buf,(size_t)-1,fmt,ap); __builtin_va_end(ap); return n;
}

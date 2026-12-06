/* kprintf.c - tiny printf for the serial console */
#include "kprintf.h"
#include "serial.h"
#include "string.h"

typedef __builtin_va_list va_list;
#define va_start(v, l) __builtin_va_start(v, l)
#define va_arg(v, t)   __builtin_va_arg(v, t)
#define va_end(v)      __builtin_va_end(v)

static void emit(const char* s, int width, int left, char pad) {
    int len = (int)strlen(s);
    int fill = width > len ? width - len : 0;
    if (!left) while (fill-- > 0) serial_putc(pad);
    while (*s) serial_putc(*s++);
    if (left)  while (fill-- > 0) serial_putc(' ');
}

static void emit_num(uint32_t v, int base, int neg, int width, int left, char pad) {
    char buf[16];
    int i = 0;
    if (v == 0) buf[i++] = '0';
    while (v) { buf[i++] = "0123456789abcdef"[v % base]; v /= base; }
    /* zero padding goes between the sign and the digits */
    if (neg && pad == '0' && !left) { serial_putc('-'); width--; neg = 0; }
    if (neg) buf[i++] = '-';
    char out[16];
    int n = 0;
    while (i > 0) out[n++] = buf[--i];
    out[n] = '\0';
    emit(out, width, left, pad);
}

void kprintf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') { serial_putc(*fmt); continue; }
        fmt++;
        int left = 0, width = 0;
        char pad = ' ';
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        switch (*fmt) {
            case 'd': {
                int v = va_arg(ap, int);
                emit_num(v < 0 ? (uint32_t)(-v) : (uint32_t)v, 10, v < 0, width, left, pad);
                break;
            }
            case 'u': emit_num(va_arg(ap, uint32_t), 10, 0, width, left, pad); break;
            case 'x': emit_num(va_arg(ap, uint32_t), 16, 0, width, left, pad); break;
            case 'p': serial_puts("0x"); emit_num(va_arg(ap, uint32_t), 16, 0, 8, 0, '0'); break;
            case 'c': { char c[2] = { (char)va_arg(ap, int), 0 }; emit(c, width, left, ' '); break; }
            case 's': { const char* s = va_arg(ap, const char*); emit(s ? s : "(null)", width, left, ' '); break; }
            case '%': serial_putc('%'); break;
            default:  serial_putc('%'); if (*fmt) serial_putc(*fmt); else fmt--; break;
        }
    }
    va_end(ap);
}

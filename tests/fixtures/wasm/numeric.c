/* Numeric + control-flow coverage module for slimium-native's WebAssembly interpreter.
 * Built offline (see tests/fixtures/wasm/README.md) into numeric.wasm; tests/native_wasm.sh
 * compares every export's result with the values V8 (node) produced for the same module.
 * Freestanding: no libc. Every test returns a 64-bit checksum of many operations. */
typedef unsigned long long u64; typedef long long i64; typedef unsigned u32; typedef int i32;
typedef unsigned char u8;

static u64 mix(u64 h, u64 v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); return h * 0xff51afd7ed558ccdull; }
static u64 fbits(double d) { union { double d; u64 u; } x; x.d = d; return x.u; }
static u32 f32bits(float f) { union { float f; u32 u; } x; x.f = f; return x.u; }
/* canonicalize NaNs: their payload/sign is nondeterministic across engines */
static u64 dcanon(double d) { return d != d ? 0x7ff8000000000000ull : fbits(d); }
static u32 fcanon(float f) { return f != f ? 0x7fc00000u : f32bits(f); }

static const i32 I32S[] = {0, 1, -1, 2, -2, 7, -7, 31, 32, 33, 0x7fffffff, (i32)0x80000000, 0x12345678, (i32)0xdeadbeef, 65535, -65536, 255, 128};
static const i64 I64S[] = {0, 1, -1, 3, -3, 63, 64, 65, 0x7fffffffffffffffll, (i64)0x8000000000000000ull, 0x123456789abcdefll, (i64)0xfedcba9876543210ull, 4294967296ll, -4294967296ll, 0xffffffffll};
#define N(a) (int)(sizeof a / sizeof a[0])

__attribute__((export_name("ints32"))) u64 ints32(void) {
    u64 h = 1;
    for (int i = 0; i < N(I32S); i++) for (int j = 0; j < N(I32S); j++) {
        i32 a = I32S[i], b = I32S[j]; u32 ua = (u32)a, ub = (u32)b;
        h = mix(h, ua + ub); h = mix(h, ua - ub); h = mix(h, ua * ub);
        if (b) { h = mix(h, ua / ub); h = mix(h, ua % ub); if (!(a == (i32)0x80000000 && b == -1)) { h = mix(h, (u32)(a / b)); h = mix(h, (u32)(a % b)); } }
        h = mix(h, ua << (ub & 31)); h = mix(h, ua >> (ub & 31)); h = mix(h, (u32)(a >> (ub & 31)));
        h = mix(h, (ua << (ub & 31)) | (ua >> ((32 - (ub & 31)) & 31)));
        h = mix(h, (ua >> (ub & 31)) | (ua << ((32 - (ub & 31)) & 31)));
        h = mix(h, (a < b) | (ua < ub) << 1 | (a <= b) << 2 | (ua >= ub) << 3 | (a == b) << 4);
        h = mix(h, ua & ub); h = mix(h, ua | ub); h = mix(h, ua ^ ub);
    }
    for (int i = 0; i < N(I32S); i++) {
        u32 a = (u32)I32S[i];
        h = mix(h, a ? (u32)__builtin_clz(a) : 32); h = mix(h, a ? (u32)__builtin_ctz(a) : 32); h = mix(h, (u32)__builtin_popcount(a));
        h = mix(h, (u32)(i32)(signed char)a); h = mix(h, (u32)(i32)(short)a); h = mix(h, (u64)(i64)(i32)a);
    }
    return h;
}
__attribute__((export_name("ints64"))) u64 ints64(void) {
    u64 h = 2;
    for (int i = 0; i < N(I64S); i++) for (int j = 0; j < N(I64S); j++) {
        i64 a = I64S[i], b = I64S[j]; u64 ua = (u64)a, ub = (u64)b;
        h = mix(h, ua + ub); h = mix(h, ua - ub); h = mix(h, ua * ub);
        if (b) { h = mix(h, ua / ub); h = mix(h, ua % ub); if (!(a == (i64)0x8000000000000000ull && b == -1)) { h = mix(h, (u64)(a / b)); h = mix(h, (u64)(a % b)); } }
        h = mix(h, ua << (ub & 63)); h = mix(h, ua >> (ub & 63)); h = mix(h, (u64)(a >> (ub & 63)));
        h = mix(h, (ua << (ub & 63)) | (ua >> ((64 - (ub & 63)) & 63)));
        h = mix(h, (a < b) | (ua < ub) << 1 | (a <= b) << 2 | (ua >= ub) << 3 | (a != b) << 4);
    }
    for (int i = 0; i < N(I64S); i++) {
        u64 a = (u64)I64S[i];
        h = mix(h, a ? (u64)__builtin_clzll(a) : 64); h = mix(h, a ? (u64)__builtin_ctzll(a) : 64); h = mix(h, (u64)__builtin_popcountll(a));
        h = mix(h, (u64)(i64)(signed char)a); h = mix(h, (u64)(i64)(short)a); h = mix(h, (u64)(i64)(i32)a); h = mix(h, (u32)a);
    }
    return h;
}
static const double DS[] = {0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, 2.5, -2.5, 3.7, -3.7, 1e300, -1e300, 1e-300, 4294967296.0, -2147483648.0, 2147483647.9,
                            9.2e18, -9.2e18, 1.8e19, 123456.789, 1.0 / 0.0, -1.0 / 0.0, 0.0 / 0.0};
static volatile double sink;
__attribute__((export_name("floats"))) u64 floats(void) {
    u64 h = 3;
    for (int i = 0; i < N(DS); i++) for (int j = 0; j < N(DS); j++) {
        double a = DS[i], b = DS[j]; float fa = (float)a, fb = (float)b;
        h = mix(h, dcanon(a + b)); h = mix(h, dcanon(a - b)); h = mix(h, dcanon(a * b)); h = mix(h, dcanon(a / b));
        h = mix(h, dcanon(__builtin_wasm_min_f64(a, b))); h = mix(h, dcanon(__builtin_wasm_max_f64(a, b))); h = mix(h, dcanon(__builtin_copysign(a, b)));
        h = mix(h, fcanon(fa + fb)); h = mix(h, fcanon(fa * fb)); h = mix(h, fcanon(fa / fb)); h = mix(h, fcanon(__builtin_wasm_min_f32(fa, fb)));
        h = mix(h, fcanon(__builtin_wasm_max_f32(fa, fb))); h = mix(h, fcanon(__builtin_copysignf(fa, fb)));
        h = mix(h, (a < b) | (a <= b) << 1 | (a == b) << 2 | (a != b) << 3 | (fa > fb) << 4 | (fa >= fb) << 5);
    }
    for (int i = 0; i < N(DS); i++) {
        double a = DS[i]; float f = (float)a;
        h = mix(h, dcanon(__builtin_sqrt(a))); h = mix(h, dcanon(__builtin_floor(a))); h = mix(h, dcanon(__builtin_ceil(a)));
        h = mix(h, dcanon(__builtin_trunc(a))); h = mix(h, dcanon(__builtin_nearbyint(a))); h = mix(h, dcanon(__builtin_fabs(a))); h = mix(h, dcanon(-a));
        h = mix(h, fcanon(__builtin_sqrtf(f))); h = mix(h, fcanon(__builtin_floorf(f))); h = mix(h, fcanon(__builtin_nearbyintf(f))); h = mix(h, fcanon(__builtin_truncf(f)));
        h = mix(h, dcanon((double)f)); h = mix(h, fcanon((float)a));
        /* saturating conversions (clang emits trunc_sat with -mnontrapping-fptoint) */
        h = mix(h, (u32)__builtin_wasm_trunc_saturate_s_i32_f64(a)); h = mix(h, (u32)__builtin_wasm_trunc_saturate_u_i32_f64(a));
        h = mix(h, (u64)__builtin_wasm_trunc_saturate_s_i64_f64(a)); h = mix(h, (u64)__builtin_wasm_trunc_saturate_u_i64_f64(a));
        h = mix(h, (u32)__builtin_wasm_trunc_saturate_s_i32_f32(f)); h = mix(h, (u64)__builtin_wasm_trunc_saturate_u_i64_f32(f));
        /* trapping conversions only where defined */
        if (a > -2147483649.0 && a < 2147483648.0) h = mix(h, (u32)__builtin_wasm_trunc_s_i32_f64(a));
        if (a > -1.0 && a < 18446744073709551616.0) h = mix(h, __builtin_wasm_trunc_u_i64_f64(a));
    }
    for (int i = 0; i < N(I64S); i++) {
        i64 v = I64S[i];
        h = mix(h, fbits((double)v)); h = mix(h, fbits((double)(u64)v)); h = mix(h, f32bits((float)v)); h = mix(h, f32bits((float)(u64)v));
        h = mix(h, fbits((double)(i32)v)); h = mix(h, fbits((double)(u32)v)); h = mix(h, f32bits((float)(u32)v));
    }
    sink = DS[0];
    return h;
}
/* br_table, indirect calls, recursion */
static u64 op0(u64 a) { return a * 3 + 1; }
static u64 op1(u64 a) { return a ^ (a >> 7); }
static u64 op2(u64 a) { return a + 0x1234; }
static u64 op3(u64 a) { return (a << 5) | (a >> 59); }
static u64 (*volatile const OPS[4])(u64) = {op0, op1, op2, op3};
static u64 fib(u32 n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static u64 ack(u64 m, u64 n) { return m == 0 ? n + 1 : n == 0 ? ack(m - 1, 1) : ack(m - 1, ack(m, n - 1)); }
__attribute__((export_name("control"))) u64 control(u32 n) {
    u64 h = 4;
    for (u32 i = 0; i < n; i++) {
        switch ((i * 7 + (u32)h) % 11) {
        case 0: h = mix(h, 1); break; case 1: h ^= 0x55; break; case 2: h += i; break; case 3: h = OPS[h & 3](h); break;
        case 4: h = mix(h, fib(i % 15)); break; case 5: h -= 99; /* fallthrough */ case 6: h *= 5; break; case 7: h = OPS[(h >> 3) & 3](h); break;
        case 8: h = mix(h, ack(2, i % 5)); break; case 9: continue; default: h = ~h;
        }
        h = mix(h, i);
    }
    return h;
}
/* memory: bulk ops, unaligned access, grow */
static u8 buf[4096];
__attribute__((export_name("memory_ops"))) u64 memory_ops(void) {
    u64 h = 5;
    for (int i = 0; i < 4096; i++) buf[i] = (u8)(i * 31 + 7);
    __builtin_memmove(buf + 3, buf + 100, 900);
    __builtin_memmove(buf + 1000, buf + 990, 500);
    __builtin_memset(buf + 2000, 0xab, 333);
    __builtin_memcpy(buf + 3000, buf + 10, 77);
    for (int i = 0; i < 4096 - 8; i += 3) { u64 v; __builtin_memcpy(&v, buf + i, 8); h = mix(h, v); u32 w; __builtin_memcpy(&w, buf + i + 1, 4); h = mix(h, w); }
    u32 before = (u32)__builtin_wasm_memory_size(0);
    i32 g = __builtin_wasm_memory_grow(0, 2);
    u32 after = (u32)__builtin_wasm_memory_size(0);
    volatile u8 *top = (volatile u8 *)(after * 65536u - 1);
    *top = 0x5a;
    h = mix(h, (u64)(after - before)); h = mix(h, (u64)(g == (i32)before)); h = mix(h, *top);
    return h;
}
/* a JS import called from wasm (also re-entrant: the import calls back into exports) */
__attribute__((import_module("env"), import_name("cb"))) i64 cb(i32 depth, i64 x, double d);
__attribute__((export_name("reenter"))) i64 reenter(i32 depth, i64 x) {
    if (depth <= 0) return x;
    return cb(depth - 1, x * 3 + depth, (double)depth / 4) + 1;
}
__attribute__((export_name("grow_and_read"))) u32 grow_and_read(u32 pages) {
    i32 old = __builtin_wasm_memory_grow(0, pages);
    if (old < 0) return 0xffffffffu;
    volatile u32 *p = (volatile u32 *)((u32)old * 65536u);
    *p = 0xC0FFEE;
    return (u32)old;
}

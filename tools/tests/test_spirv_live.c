// The live-binding analysis (plugin/nvmtl_spirv_live.h) on small modules made here, on cut and altered ones, and on real ones.
//   clang -O1 -g -fsanitize=address,undefined -Iplugin tools/tests/test_spirv_live.c -o /tmp/t && /tmp/t [file.spv ...]
#include "nvmtl_spirv_live.h"
#include <stdio.h>
static int bad; static uint32_t m[4096]; static size_t n;
#define CHECK(c, what) do { if (!(c)) { bad++; printf("FAIL %s\n", what); } } while (0)
static void I(uint32_t op, int k, const uint32_t *a) { m[n++] = (uint32_t)(k + 1) << 16 | op; for (int i = 0; i < k; i++) m[n++] = a[i]; }
#define OP(op, ...) I(op, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})
enum { T = 1, IMG, OUT, V, W, A, B, C, F, L, SUB, X, Y, Z, HEAP, L2, TV, TA, TS, TP, K, BOUND = 40 };
static void start(void) { n = 0; m[n++] = 0x07230203; m[n++] = 0x10600; m[n++] = 0; m[n++] = BOUND; m[n++] = 0;
    OP(71, IMG, 33, 32); OP(71, IMG, 34, 0); OP(71, SUB, 33, 192); OP(71, SUB, 34, 3); OP(71, HEAP, 33, 0); OP(71, HEAP, 34, 2);
    OP(59, T, IMG, 0); OP(59, T, SUB, 0); OP(59, T, HEAP, 0); OP(59, T, OUT, 3); OP(54, T, F, 0, T); OP(248, L); OP(59, T, V, 7); OP(59, T, W, 7); }
static uint64_t r[NVMTL_LIVE_WORDS]; static int run(void) { return nvmtl_spirv_live(m, n * 4, 2, r); }
static int tex(void) { return (int)(r[0] >> 32 & 1); } static int sub(void) { return (int)(r[3] & 1); }
int main(int c, char **v)
{
    start(); OP(61, T, A, IMG); OP(98, T, B, SUB, A); OP(62, V, B); OP(43, T, C, 5); OP(62, OUT, C); OP(253, 0); n -= 1; m[n - 1] = 1u << 16 | 253; OP(56, 0); n--; m[n - 1] = 1u << 16 | 56;
    CHECK(run() && !tex() && !sub(), "loaded into a variable nobody reads");
    start(); OP(61, T, A, SUB); OP(62, V, A); OP(61, T, B, V); OP(129, T, C, B, B); OP(62, OUT, C); CHECK(run() && sub() && !tex(), "through a variable to the output");
    start(); OP(61, T, A, SUB); OP(62, V, A); OP(61, T, B, V); OP(62, W, B); OP(61, T, C, W); OP(62, OUT, C); CHECK(run() && sub(), "through two variables");
    start(); OP(61, T, A, SUB); OP(250, A, L, L2); OP(248, L2); CHECK(run() && sub(), "only in a condition");
    start(); OP(61, T, A, IMG); OP(65, T, X, V, C); OP(62, X, A); CHECK(run() && tex(), "stored into a part of a variable");
    start(); OP(61, T, A, IMG); OP(57, T, X, F, A); CHECK(run() && tex(), "passed to a function");
    start(); OP(61, T, A, IMG); OP(99, HEAP, C, A); CHECK(run() && tex() && !(r[0] & 1), "written to an image; the heap does not count");
    start(); OP(61, T, A, IMG); OP(12, T, X, Y, 35, A, V); CHECK(run() && tex(), "Modf stores through its pointer");
    start(); OP(61, T, A, SUB); OP(245, T, X, A, L, C, L2); OP(62, OUT, X); CHECK(run() && sub(), "through a phi");
    start(); OP(61, T, A, SUB); OP(228, X, Y, Z, A); CHECK(run() && sub(), "atomic store");
    // the address table: struct { array of 8 bytes } at binding 640; texture n's handle is at 64 + n
#define TAB(stride) start(); OP(71, TV, 33, 640); OP(71, TA, 6, stride); OP(30, TS, TA); OP(32, TP, 2, TS); OP(59, TP, TV, 2); OP(43, T, K, k_); OP(43, T, C, 0)
    { uint32_t k_ = 64; TAB(8); OP(65, T, X, TV, C, K, C); OP(61, T, A, X); OP(65, T, Y, HEAP, C, A); OP(61, T, B, Y); OP(62, OUT, B); CHECK(run() && r[0] == 1ull << 32 && !r[1] && !r[2], "texture 0 by its handle"); }
    { uint32_t k_ = 64 + 127; TAB(8); OP(65, T, X, TV, C, K); OP(61, T, A, X); OP(62, OUT, A); CHECK(run() && !r[0] && !r[1] && r[2] == 1ull << 31, "texture 127 by its handle"); }
    { uint32_t k_ = 66; TAB(8); OP(65, T, X, TV, C, K, C); OP(61, T, A, X); OP(62, V, A); CHECK(run() && !r[0] && !r[1] && !r[2], "a handle nobody uses"); }
    { uint32_t k_ = 3; TAB(8); OP(65, T, X, TV, C, K, C); OP(61, T, A, X); OP(62, OUT, A); CHECK(run() && !r[0] && !r[1] && !r[2], "a buffer's address is no texture"); }
    { uint32_t k_ = 40; TAB(8); OP(65, T, X, TV, C, K, C); OP(61, T, A, X); OP(62, OUT, A); CHECK(run() && r[0] == ~0ull << 32 && r[1] == ~0ull && r[2] == 0xffffffffull, "the table's own address: all"); }
    { uint32_t k_ = 192; TAB(8); OP(65, T, X, TV, C, K, C); OP(61, T, A, X); OP(62, OUT, A); CHECK(run() && r[1] == ~0ull, "past the table: all"); }
    { uint32_t k_ = 64; TAB(4); OP(65, T, X, TV, C, K, C); OP(61, T, A, X); OP(62, OUT, A); CHECK(run() && r[1] == ~0ull, "another layout: all"); }
    { uint32_t k_ = 64; TAB(8); OP(128, T, B, K, K); OP(65, T, X, TV, C, B, C); OP(61, T, A, X); OP(62, OUT, A); CHECK(run() && r[1] == ~0ull, "a place not constant: all"); }
    { uint32_t k_ = 64; TAB(8); OP(61, T, A, TV); OP(62, OUT, A); CHECK(run() && r[1] == ~0ull, "the table read whole: all"); }
    start(); OP(61, T, A, SUB); OP(5364, A); CHECK(!run() && !r[3], "an unknown instruction: no answer");
    start(); OP(61, T, A, SUB); OP(61, T, A, SUB); CHECK(!run(), "an id made twice: no answer");
    CHECK(!nvmtl_spirv_live(NULL, 0, 2, r) && !nvmtl_spirv_live(m, 12, 2, r) && !nvmtl_spirv_live(m, n * 4 - 1, 2, r), "too short");
    unsigned seed = 1; start(); OP(61, T, A, SUB); OP(62, V, A); OP(61, T, B, V); OP(62, OUT, B); const size_t k = n; uint32_t keep[4096]; memcpy(keep, m, k * 4);
    for (int i = 0; i < 200000; i++) { memcpy(m, keep, k * 4); for (int j = 0; j < 3; j++) m[(size_t)rand_r(&seed) % k] = rand_r(&seed) % 4 ? (uint32_t)rand_r(&seed) % 70 : (uint32_t)rand_r(&seed); (void)nvmtl_spirv_live(m, ((size_t)rand_r(&seed) % (k + 1)) * 4, 2, r); }
    for (int i = 1; i < c; i++) { FILE *f = fopen(v[i], "rb"); if (!f) continue; fseek(f, 0, SEEK_END); long s = ftell(f); rewind(f); void *p = malloc((size_t)s); if (fread(p, 1, (size_t)s, f) != (size_t)s) return 1; fclose(f);
        const int ok = nvmtl_spirv_live(p, (size_t)s, 2, r); printf("%s %s live %016llx %016llx %016llx %016llx\n", strrchr(v[i], '/') ? strrchr(v[i], '/') + 1 : v[i], ok ? "ok" : "UNKNOWN", r[0], r[1], r[2], r[3]); free(p); }
    printf(bad ? "%d failures\n" : "ok\n", bad); return bad != 0;
}

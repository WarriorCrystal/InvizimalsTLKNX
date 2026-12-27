/* xlat_test in.hlsl vs|ps : translate one shader and print it. */
#include "d3d12_gl_xlat.h"
#include <stdio.h>
#include <stdlib.h>
int main(int c, char** v)
{
    FILE* f = c > 2 ? fopen(v[1], "rb") : 0; if (!f) return 2;
    static char b[1 << 20]; size_t n = fread(b, 1, sizeof b, f); char* e = 0;
    char* o = hlsl_to_glsl(b, n, v[2][0] == 'p', &e);
    puts(o ? o : e); return o ? 0 : 1;
}

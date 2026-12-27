#pragma once
#define NXS_MAX (256 + 960)   /* frames one call can write */
int  nxs_block(const float* in, int n, float like, float* out);
int  nxs_conceal(float* out);
void nxs_reset(void);
extern float nxs_like;

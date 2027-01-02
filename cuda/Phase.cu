#include <cmath>
#include <cuda_runtime.h>
__global__ void angles(const float2 *src, float *dst, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n)
    dst[i] = atan2f(src[i].y, src[i].x);
}
extern "C" __declspec(dllexport) int qsarAngles(const void *src, float *dst,
                                                int n) {
  if (n <= 0 || !src || !dst)
    return 0;
  float2 *a = nullptr;
  float *b = nullptr;
  bool ok = cudaMalloc(&a, sizeof(float2) * n) == cudaSuccess &&
            cudaMalloc(&b, sizeof(float) * n) == cudaSuccess &&
            cudaMemcpy(a, src, sizeof(float2) * n, cudaMemcpyHostToDevice) ==
                cudaSuccess;
  if (ok) {
    angles<<<(n + 255) / 256, 256>>>(a, b, n);
    ok = cudaGetLastError() == cudaSuccess &&
         cudaMemcpy(dst, b, sizeof(float) * n, cudaMemcpyDeviceToHost) ==
             cudaSuccess;
  }
  if (a)
    cudaFree(a);
  if (b)
    cudaFree(b);
  return ok ? 1 : 0;
}

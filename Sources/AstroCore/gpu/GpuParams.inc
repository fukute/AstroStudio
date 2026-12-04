// Parameters of every GPU kernel (GpuKernels.inc); the same struct for Metal and C++ (4-byte fields).
ASTRO_GPU_SOURCE(
struct KP {
    int W; int H; int c00; int c10; int c01; int c11; int r; int n; int k0; int k1; int k2; int k3;
    float a; float b; float c; float d; float e; float f; float g; float h;
    float m0; float m1; float m2; float m3; float m4; float m5; float m6; float m7; float m8;
};
)

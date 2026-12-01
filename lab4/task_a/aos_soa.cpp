#include <iostream>
#include <vector>
#include <chrono>
#include <cstdint>
#include <numeric>
#include <algorithm>

const int NUM_PARTICLES = 10000000;

struct Particle {
    float x, y, z;
    float vx, vy, vz;
    uint32_t color;
};

struct SoA_Particles {
    std::vector<float> x, y, z;
    std::vector<float> vx, vy, vz;
    std::vector<uint32_t> color;

    SoA_Particles(int n) : x(n), y(n), z(n), vx(n), vy(n), vz(n), color(n) {}
};

void update_aos(std::vector<Particle>& particles) {
    for (auto& p : particles) {
        p.x += p.vx;
        p.y += p.vy;
        p.z += p.vz;
    }
}

void update_soa(SoA_Particles& p) {
    int n = p.x.size();
    for (int i = 0; i < n; ++i) {
        p.x[i] += p.vx[i];
        p.y[i] += p.vy[i];
        p.z[i] += p.vz[i];
    }
}

int main() {
    std::vector<Particle> aos(NUM_PARTICLES);
    SoA_Particles soa(NUM_PARTICLES);

    // Initialize data to avoid optimization away and have some values
    for (int i = 0; i < NUM_PARTICLES; ++i) {
        aos[i] = {1.0f, 2.0f, 3.0f, 0.1f, 0.2f, 0.3f, 0xFF0000FF};
        soa.x[i] = 1.0f; soa.y[i] = 2.0f; soa.z[i] = 3.0f;
        soa.vx[i] = 0.1f; soa.vy[i] = 0.2f; soa.vz[i] = 0.3f;
        soa.color[i] = 0xFF0000FF;
    }

    auto run_bench = [](auto func, const std::string& name) {
        double min_time = 1e18;
        for (int i = 0; i < 5; ++i) {
            auto start = std::chrono::high_resolution_clock::now();
            func();
            auto end = std::chrono::high_resolution_clock::now();
            std::chrono::duration<double, std::milli> diff = end - start;
            min_time = std::min(min_time, diff.count());
        }
        std::cout << name << " min time: " << min_time << " ms" << std::endl;
        return min_time;
    };

    double t_aos = run_bench([&]() { update_aos(aos); }, "AoS");
    double t_soa = run_bench([&]() { update_soa(soa); }, "SoA");

    std::cout << "Speedup SoA vs AoS: " << t_aos / t_soa << "x" << std::endl;

    // Use values to prevent optimization
    std::cout << "Verification (AoS[0].x): " << aos[0].x << " SoA.x[0]: " << soa.x[0] << std::endl;

    return 0;
}

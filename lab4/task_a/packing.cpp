#include <iostream>
#include <cstdint>

struct Mixed {
    char a;
    int b;
    char c;
    double d;
    short e;
};

struct __attribute__((packed)) MixedPacked {
    char a;
    int b;
    char c;
    double d;
    short e;
};

int main() {
    std::cout << "Size of Mixed: " << sizeof(Mixed) << " bytes" << std::endl;
    std::cout << "Size of MixedPacked: " << sizeof(MixedPacked) << " bytes" << std::endl;

    MixedPacked mp;
    int* p_b = &mp.b;
    std::cout << "Address of mp.b: " << p_b << std::endl;
    std::cout << "Value of mp.b: " << *p_b << std::endl;

    return 0;
}

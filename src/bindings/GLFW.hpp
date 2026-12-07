#pragma once
#include <Geode/Geode.hpp>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <cstddef>
#include <cstdint>

//these are lowkey clanked but i couldnt find any bindings
namespace glfw {
    template <class T>
    struct Field {
        std::ptrdiff_t offset;

        T& operator()(void* object) const {
            return *reinterpret_cast<T*>(reinterpret_cast<std::uintptr_t>(object) + offset);
        }
    };

    struct Window {
        static constexpr Field<int> resizable { 0x08 };
        static constexpr Field<int> decorated { 0x0c };
        static constexpr Field<int> autoIconify { 0x10 };
        static constexpr Field<int> floating { 0x14 };

        static constexpr Field<GLFWmonitor*> monitor { 0x48 };

        static constexpr Field<int> numer { 0x2c8 };
        static constexpr Field<int> denom { 0x2cc };
        // RobTop addition
        static constexpr Field<int> frameWidth { 0x2d4 };
        static constexpr Field<int> frameHeight { 0x2d8 };
        static constexpr Field<HWND> handle { 0x370 };
    };
}
#pragma once
#include <d3d11.h>

// commands.cpp also links into a standalone COM fixture without the DLL.
// The DLL installs the lookup once at initialization, before creating devices.
inline void (*getContextDevice)(ID3D11DeviceContext*, ID3D11Device**) noexcept =
    [](ID3D11DeviceContext* real, ID3D11Device** out) noexcept {
        if (out) real->GetDevice(out);
    };

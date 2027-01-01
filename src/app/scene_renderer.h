// Zeichnet im Menü-Modus den Raum (Boden mit Raster) und kopiert das Bildschirmbild.
#pragma once

#include "core/math.h"
#include "win/common.h"

namespace vra {

struct Fov {
    float left, right, up, down;  // Winkel in Radiant wie in XrFovf
};

class SceneRenderer {
public:
    bool init(ID3D11Device* device);

    void drawRoom(ID3D11DeviceContext* context, const Pose& eye, const Fov& fov, ID3D11Texture2D* target,
                  DXGI_FORMAT format, uint32_t width, uint32_t height);
    // Skaliert den Bereich 0..srcWidth/srcHeight der Quelle auf das ganze Ziel. Quelle und Ziel
    // enthalten sRGB-kodierte Farben.
    void copyImage(ID3D11DeviceContext* context, ID3D11Texture2D* source, uint32_t srcWidth, uint32_t srcHeight,
                   ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width, uint32_t height);

private:
    void draw(ID3D11DeviceContext* context, ID3D11PixelShader* shader, const float (&constants)[16],
              ID3D11ShaderResourceView* source, ID3D11Texture2D* target, DXGI_FORMAT format, uint32_t width,
              uint32_t height);

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_room, m_copy;
    ComPtr<ID3D11Buffer> m_constants;
    ComPtr<ID3D11SamplerState> m_sampler;
};

}  // namespace vra

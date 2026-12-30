#pragma once
// Цвета имён Legacy для UI. Без ImGui: 0xRRGGBB, индекс — позиция в roller::knownLegacy.
#include "core/Roll.h"
#include <array>

namespace roller {

inline constexpr std::array<unsigned,14> legacyRgb={
    0xE13C3Cu,   // Ruby
    0x5F8CFFu,   // Sapphire
    0xFF962Du,   // Topaz
    0xE68CBEu,   // Bismuth
    0xFFCD3Cu,   // Gold
    0xC3CD3Cu,   // Sulphur
    0x6EDC8Cu,   // Jade
    0xB46EE6u,   // Amethyst
    0x9696A0u,   // Basalt
    0x96E6F0u,   // Diamond
    0xAF967Du,   // Granite
    0xBECDDCu,   // Quicksilver
    0xD7DCE1u,   // Silver
    0x7D8296u};  // Stibnite

static_assert(legacyRgb.size()==std::size(knownLegacy),"палитра не совпала с knownLegacy");

constexpr bool paletteUsable() {
    for (size_t i=0;i<legacyRgb.size();++i) {
        if (legacyRgb[i]>0xFFFFFFu) return false;
        for (size_t j=i+1;j<legacyRgb.size();++j) if (legacyRgb[i]==legacyRgb[j]) return false;
    }
    return true;
}
static_assert(paletteUsable(),"цвета Legacy обязаны быть различны и лежать в 0x000000..0xFFFFFF");

// Цвет имени по id; неизвестный id — 0, вызывающий красит сам.
constexpr unsigned rgbOf(int id) {
    for (size_t i=0;i<legacyRgb.size();++i) if (knownLegacy[i].id==id) return legacyRgb[i];
    return 0;
}

}  // namespace roller
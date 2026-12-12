/* FormantWarp.h */

#pragma once

#include <array>
#include <cmath>
#include <algorithm>

// Три формантные зоны: сдвиг по частоте и усиление.
// Общая математика для обработки и для графика.
namespace FormantWarp
{
    constexpr int numZones = 3;
    constexpr float maxZoneShift = 5.0f;   // полутонов
    constexpr float maxZoneGain = 12.0f;   // дБ
    constexpr float lowEdge = 100.0f;      // ниже и выше частоты не двигаем
    constexpr float highEdge = 6000.0f;
    constexpr float minSpacing = 1.1f;     // точки не должны пересекаться
    constexpr float bellWidth = 0.3f;      // ширина усиления, в октавах

    // Диапазоны центров не пересекаются.
    constexpr std::array<float, numZones> minCenter { 250.0f, 1000.0f, 2500.0f };
    constexpr std::array<float, numZones> maxCenter { 900.0f, 2200.0f, 3800.0f };
    constexpr std::array<float, numZones> defaultCenter { 500.0f, 1400.0f, 2800.0f };

    struct Zones
    {
        std::array<float, numZones> center = defaultCenter; // Гц
        std::array<float, numZones> shift {};               // полутона
        std::array<float, numZones> gain {};                // дБ
    };

    // Куда переезжают центры (с защитой от пересечения).
    inline std::array<float, numZones> movedAnchors(const Zones& z)
    {
        std::array<float, numZones> moved {};
        float lower = lowEdge * minSpacing;

        for (int i = 0; i < numZones; ++i)
        {
            moved[i] = std::max(
                lower, z.center[i] * std::pow(2.0f, z.shift[i] / 12.0f));
            lower = moved[i] * minSpacing;
        }

        float upper = highEdge / minSpacing;

        for (int i = numZones - 1; i >= 0; --i)
        {
            moved[i] = std::min(moved[i], upper);
            upper = moved[i] / minSpacing;
        }

        return moved;
    }

    // Из какой исходной частоты брать огибающую для частоты f.
    inline float sourceFrequency(float f, const Zones& z)
    {
        if (f <= lowEdge || f >= highEdge)
            return f;

        const auto moved = movedAnchors(z);
        float x0 = lowEdge, y0 = lowEdge;

        for (int i = 0; i < numZones; ++i)
        {
            if (f < moved[i])
                return y0 + (z.center[i] - y0) * (f - x0) / (moved[i] - x0);

            x0 = moved[i];
            y0 = z.center[i];
        }

        return y0 + (highEdge - y0) * (f - x0) / (highEdge - x0);
    }

    // Усиление в дБ: "колокол" вокруг каждой передвинутой точки.
    inline float gainDb(float f, const Zones& z)
    {
        if (f <= 0.0f)
            return 0.0f;

        const auto moved = movedAnchors(z);
        float total = 0.0f;

        for (int i = 0; i < numZones; ++i)
        {
            const float distance = std::log2(f / moved[i]) / bellWidth;
            total += z.gain[i] * std::exp(-0.5f * distance * distance);
        }

        return total;
    }
}

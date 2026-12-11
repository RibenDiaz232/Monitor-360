#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

struct AmbisonicsDecoder714 {
    float matrix[12][16] = { { 0.0f } }; // [bus 0..11][ACN 0..15]
    int   activeOrder = 0;               // 1 (4ch), 2 (9ch), 3 (16ch)
    int   activeChannels = 0;

    static void EvalSN3D(float azDegMon360, float elDeg, float outY[16]) {
        constexpr float kDeg2Rad = 3.14159265358979323846f / 180.0f;
        // Convencion Ambisonics: azimut positivo hacia la IZQUIERDA (opuesto a Monitor 360)
        float theta = -azDegMon360 * kDeg2Rad;
        float phi   =  elDeg * kDeg2Rad;

        float cosPhi = std::cos(phi);
        float x = cosPhi * std::cos(theta); // Frente (+X)
        float y = cosPhi * std::sin(theta); // Izquierda (+Y)
        float z = std::sin(phi);            // Arriba (+Z)

        // Orden 0 (1 ch)
        outY[0] = 1.0f;

        // Orden 1 (ACN 1..3: Y, Z, X)
        outY[1] = y;
        outY[2] = z;
        outY[3] = x;

        // Orden 2 (ACN 4..8)
        constexpr float kSqrt3     = 1.73205081f;
        constexpr float kSqrt3Half = 0.86602540f;
        outY[4] = kSqrt3 * x * y;
        outY[5] = kSqrt3 * y * z;
        outY[6] = 0.5f * (3.0f * z * z - 1.0f);
        outY[7] = kSqrt3 * x * z;
        outY[8] = kSqrt3Half * (x * x - y * y);

        // Orden 3 (ACN 9..15)
        constexpr float kSqrt5_8    = 0.79056942f;
        constexpr float kSqrt15     = 3.87298335f;
        constexpr float kSqrt15Half = 1.93649167f;
        constexpr float kSqrt3_8    = 0.61237244f;
        float x2 = x * x, y2 = y * y, z2 = z * z;
        outY[9]  = kSqrt5_8 * y * (3.0f * x2 - y2);
        outY[10] = kSqrt15 * x * y * z;
        outY[11] = kSqrt3_8 * y * (5.0f * z2 - 1.0f);
        outY[12] = 0.5f * z * (5.0f * z2 - 3.0f);
        outY[13] = kSqrt3_8 * x * (5.0f * z2 - 1.0f);
        outY[14] = kSqrt15Half * z * (x2 - y2);
        outY[15] = kSqrt5_8 * x * (x2 - 3.0f * y2);
    }

    void Configure(int ambiChannelCount, bool feedLfeFromW) {
        for (int b = 0; b < 12; ++b)
            for (int a = 0; a < 16; ++a)
                matrix[b][a] = 0.0f;

        if (ambiChannelCount >= 16)      { activeOrder = 3; activeChannels = 16; }
        else if (ambiChannelCount >= 9)  { activeOrder = 2; activeChannels = 9; }
        else if (ambiChannelCount >= 4)  { activeOrder = 1; activeChannels = 4; }
        else                             { activeOrder = 0; activeChannels = 0; return; }

        // Pesos max-rE por orden armonico para evitar lobulos laterales
        float aOrd[4] = { 1.0f, 0.5774f, 0.0f, 0.0f };
        if (activeOrder == 2)      { aOrd[1] = 0.7746f; aOrd[2] = 0.4000f; }
        else if (activeOrder == 3) { aOrd[1] = 0.8611f; aOrd[2] = 0.6124f; aOrd[3] = 0.3046f; }

        float normDiv = 0.0f;
        for (int l = 0; l <= activeOrder; ++l) normDiv += aOrd[l] * static_cast<float>(2 * l + 1);
        if (normDiv < 0.001f) normDiv = 1.0f;

        // Angulos nominales 7.1.4 de Monitor 360 (piso = 0 deg, techo = +45 deg)
        static const float SPK_AZ[12] = { -30.0f, 30.0f, 0.0f, 0.0f, -90.0f, 90.0f, -145.0f, 145.0f, -45.0f, 45.0f, -135.0f, 135.0f };
        static const float SPK_EL[12] = {   0.0f,  0.0f, 0.0f, 0.0f,   0.0f,  0.0f,    0.0f,   0.0f,  45.0f, 45.0f,   45.0f,  45.0f };

        for (int b = 0; b < 12; ++b) {
            if (b == 3) {
                matrix[3][0] = 0.0f; // Conforme a IAMF: la escena Ambisonics no inyecta banda ancha al LFE
                continue;
            }
            float yVal[16] = { 0.0f };
            EvalSN3D(SPK_AZ[b], SPK_EL[b], yVal);
            for (int acn = 0; acn < activeChannels; ++acn) {
                int l = (acn == 0) ? 0 : ((acn <= 3) ? 1 : ((acn <= 8) ? 2 : 3));
                float ordGain = (aOrd[l] * static_cast<float>(2 * l + 1)) / normDiv;
                // Escala de seguridad para 11 altavoces simultaneos
                matrix[b][acn] = ordGain * yVal[acn] * 0.72f;
            }
        }
    }

    inline void AccumulateFrame(const float* acnSamples, int count, float outBus12[12]) const {
        int n = std::min(count, activeChannels);
        if (n <= 0) return;
        for (int b = 0; b < 12; ++b) {
            float sum = 0.0f;
            const float* row = matrix[b];
            for (int a = 0; a < n; ++a) sum += row[a] * acnSamples[a];
            outBus12[b] += sum;
        }
    }
};
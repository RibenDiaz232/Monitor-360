#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

struct JocBitReader {
    const uint8_t* data = nullptr;
    size_t totalBits = 0;
    size_t pos = 0;

    JocBitReader(const uint8_t* ptr, size_t byteLen, size_t startBit = 0)
        : data(ptr), totalBits(byteLen * 8), pos(startBit) {}

    size_t BitsLeft() const { return (pos < totalBits) ? (totalBits - pos) : 0; }

    bool ReadBits(int count, uint32_t& outVal) {
        if (count < 0 || count > 32 || BitsLeft() < static_cast<size_t>(count)) return false;
        uint32_t v = 0;
        for (int i = 0; i < count; ++i) {
            size_t byteIdx = pos >> 3;
            int bitInByte = 7 - static_cast<int>(pos & 7);
            v = (v << 1) | ((data[byteIdx] >> bitInByte) & 1u);
            pos++;
        }
        outVal = v;
        return true;
    }

    bool SkipBits(size_t count) {
        if (BitsLeft() < count) return false;
        pos += count;
        return true;
    }

    bool ReadVariableBits(int n, uint32_t& outVal) {
        uint32_t val = 0;
        for (int iter = 0; iter < 6; ++iter) {
            uint32_t chunk = 0, more = 0;
            if (!ReadBits(n, chunk) || !ReadBits(1, more)) return false;
            val += chunk;
            if (more == 0) {
                outVal = val;
                return true;
            }
            val = (val + 1u) << n;
        }
        return false;
    }

    bool ReadUnalignedBytes(size_t byteCount, std::vector<uint8_t>& outBuf) {
        if (BitsLeft() < byteCount * 8) return false;
        outBuf.resize(byteCount);
        for (size_t i = 0; i < byteCount; ++i) {
            uint32_t b = 0;
            if (!ReadBits(8, b)) return false;
            outBuf[i] = static_cast<uint8_t>(b);
        }
        return true;
    }
};

struct OamdObjPos3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    bool  valid = false;
};

struct OamdFrameSnapshot {
    OamdObjPos3 slots[16]{};
    int objectCount = 0;
};

inline bool ExtractOamdPayloadFromEac3Packet(const uint8_t* pktData, size_t pktSize,
                                             std::vector<uint8_t>& outOamdBytes) {
    outOamdBytes.clear();
    if (!pktData || pktSize < 8) return false;

    const size_t totalBits = pktSize * 8;
    uint32_t window = 0;

    for (size_t bit = 0; bit < totalBits; ++bit) {
        uint8_t curBit = (pktData[bit >> 3] >> (7 - (bit & 7))) & 1u;
        window = ((window << 1) | curBit) & 0xFFFFu;
        if (bit < 15 || window != 0x5838u) continue;

        size_t candidateStart = bit - 15;
        JocBitReader br(pktData, pktSize, candidateStart + 16);

        uint32_t containerLenBytes = 0, version = 0, keyId = 0;
        if (!br.ReadBits(16, containerLenBytes)) continue;
        if (containerLenBytes < 4 || candidateStart + 32 + static_cast<size_t>(containerLenBytes) * 8 > totalBits) {
            continue;
        }
        if (!br.ReadBits(2, version) || !br.ReadBits(3, keyId)) continue;
        if (version != 0) continue;

        size_t containerEndBit = candidateStart + 32 + static_cast<size_t>(containerLenBytes) * 8;

        while (br.pos + 5 <= containerEndBit) {
            uint32_t payloadId = 0;
            if (!br.ReadBits(5, payloadId)) break;
            if (payloadId == 0) break;
            if (payloadId == 31) {
                uint32_t extId = 0;
                if (!br.ReadVariableBits(5, extId)) break;
                payloadId = 31 + extId;
            }

            uint32_t smploffste = 0, duratione = 0, groupide = 0, codecdatae = 0, discardUnk = 0;
            if (!br.ReadBits(1, smploffste)) break;
            if (smploffste && !br.SkipBits(12)) break;
            if (!br.ReadBits(1, duratione)) break;
            if (duratione) {
                uint32_t dur = 0;
                if (!br.ReadVariableBits(11, dur)) break;
            }
            if (!br.ReadBits(1, groupide)) break;
            if (groupide) {
                uint32_t gid = 0;
                if (!br.ReadVariableBits(2, gid)) break;
            }
            if (!br.ReadBits(1, codecdatae)) break;
            if (codecdatae && !br.SkipBits(8)) break;
            if (!br.ReadBits(1, discardUnk)) break;
            if (!discardUnk) {
                uint32_t frameAligned = 0;
                if (!br.ReadBits(1, frameAligned)) break;
                if (frameAligned && !br.SkipBits(9)) break;
            }

            uint32_t payloadSizeBytes = 0;
            if (!br.ReadVariableBits(8, payloadSizeBytes)) break;
            if (br.pos + static_cast<size_t>(payloadSizeBytes) * 8 > containerEndBit) break;

            if (payloadId == 11 && payloadSizeBytes > 0) {
                return br.ReadUnalignedBytes(payloadSizeBytes, outOamdBytes);
            } else {
                if (!br.SkipBits(static_cast<size_t>(payloadSizeBytes) * 8)) break;
            }
        }
    }
    return false;
}

inline bool ParseOamdAbsoluteFrame(const std::vector<uint8_t>& oamdBytes, OamdFrameSnapshot& outFrame) {
    outFrame = OamdFrameSnapshot{};
    JocBitReader br(oamdBytes.data(), oamdBytes.size(), 0);

    uint32_t synVer = 0, objCode = 0, dynOnly = 0, lfe = 0, altData = 0, elemCount = 0;
    if (!br.ReadBits(2, synVer) || !br.ReadBits(5, objCode)) return false;
    uint32_t objCount = (objCode < 31) ? (objCode + 1) : 32;
    if (objCount > 16) objCount = 16;

    if (!br.ReadBits(1, dynOnly) || dynOnly == 0) return false;
    if (!br.ReadBits(1, lfe) || !br.ReadBits(1, altData) || !br.ReadBits(4, elemCount)) return false;

    for (uint32_t e = 0; e < elemCount; ++e) {
        uint32_t elemId = 0, sizeCode = 0;
        if (!br.ReadBits(4, elemId) || !br.ReadVariableBits(4, sizeCode)) break;
        size_t elemBits = static_cast<size_t>(sizeCode + 1u) * 8;
        size_t bodyStart = br.pos;
        if (br.BitsLeft() < elemBits) break;

        if (elemId == 1) {
            outFrame.objectCount = static_cast<int>(objCount);
            size_t dynStart = 0;
            if (lfe != 0 && objCount > 0) {
                outFrame.slots[0] = { 0.5f, 0.5f, 0.0f, true };
                dynStart = 1;
            }
            size_t dynCount = objCount - dynStart;
            if (elemBits < 21 + dynCount * 31) return false;

            JocBitReader ob(oamdBytes.data(), oamdBytes.size(), bodyStart + 21);
            int okSlots = static_cast<int>(dynStart);
            for (size_t i = 0; i < dynCount; ++i) {
                uint32_t hdr3 = 0, rawX = 0, rawY = 0, zSign = 0, rawZ = 0, trail = 0;
                if (!ob.ReadBits(3, hdr3) || !ob.ReadBits(6, rawX) || !ob.ReadBits(6, rawY) ||
                    !ob.ReadBits(1, zSign) || !ob.ReadBits(4, rawZ) || !ob.ReadBits(11, trail)) {
                    break;
                }
                if (hdr3 == 0x7u) {
                    float fx = std::min<float>(1.0f, static_cast<float>(rawX) / 62.0f);
                    float fy = std::min<float>(1.0f, static_cast<float>(rawY) / 62.0f);
                    float fz = std::clamp<float>(static_cast<float>(rawZ) / 15.0f, 0.0f, 1.0f);
                    if (zSign == 0 && rawZ > 0) fz = 0.0f;
                    outFrame.slots[dynStart + i] = { fx, fy, fz, true };
                    okSlots++;
                }
            }
            return (okSlots == static_cast<int>(objCount));
        }
        br.pos = bodyStart + elemBits;
    }
    return false;
}

// Cola sincronizada por muestra entre DecoderThreadProc (productor) y DrawVisualizerAndMeters (consumidor UI)
struct OamdLiveSyncBuffer {
    struct Entry {
        int64_t samplePos = 0;
        OamdFrameSnapshot snap{};
    };

    SRWLOCK rwLock = SRWLOCK_INIT;
    std::deque<Entry> entries;
    static constexpr size_t MAX_ENTRIES = 256; // ~8.2 s de ventana a 48 kHz

    void Clear() {
        AcquireSRWLockExclusive(&rwLock);
        entries.clear();
        ReleaseSRWLockExclusive(&rwLock);
    }

    void Push(int64_t samplePos, const OamdFrameSnapshot& snap) {
        AcquireSRWLockExclusive(&rwLock);
        if (!entries.empty() && samplePos < entries.back().samplePos) {
            entries.clear();
        }
        entries.push_back({ samplePos, snap });
        while (entries.size() > MAX_ENTRIES) {
            entries.pop_front();
        }
        ReleaseSRWLockExclusive(&rwLock);
    }

    bool SampleInterpolated(int64_t playSample, OamdFrameSnapshot& outSnap) {
        AcquireSRWLockShared(&rwLock);
        if (entries.empty()) {
            ReleaseSRWLockShared(&rwLock);
            return false;
        }

        if (playSample <= entries.front().samplePos || entries.size() == 1) {
            outSnap = entries.front().snap;
            ReleaseSRWLockShared(&rwLock);
            return true;
        }
        if (playSample >= entries.back().samplePos) {
            outSnap = entries.back().snap;
            ReleaseSRWLockShared(&rwLock);
            return true;
        }

        // Busqueda del intervalo [e0, e1] que contiene playSample
        size_t idx = 0;
        while (idx + 1 < entries.size() && entries[idx + 1].samplePos < playSample) {
            idx++;
        }
        const Entry& e0 = entries[idx];
        const Entry& e1 = entries[idx + 1];

        int64_t span = e1.samplePos - e0.samplePos;
        float alpha = (span > 0) ? std::clamp<float>(static_cast<float>(playSample - e0.samplePos) / static_cast<float>(span), 0.0f, 1.0f) : 0.0f;

        outSnap.objectCount = e0.snap.objectCount;
        for (int i = 0; i < 16; ++i) {
            const OamdObjPos3& a = e0.snap.slots[i];
            const OamdObjPos3& b = e1.snap.slots[i];
            outSnap.slots[i].x = a.x + (b.x - a.x) * alpha;
            outSnap.slots[i].y = a.y + (b.y - a.y) * alpha;
            outSnap.slots[i].z = a.z + (b.z - a.z) * alpha;
            outSnap.slots[i].valid = a.valid || b.valid;
        }

        ReleaseSRWLockShared(&rwLock);
        return true;
    }
};

struct DawRoomBox {
    float outL, outT, outR, outB;
    float inL,  inT,  inR,  inB;
};

inline void ProjectDawRoomPoint(const DawRoomBox& rb, float x, float y, float z, POINT& outPt, float& outScale) {
    float left   = rb.inL + (rb.outL - rb.inL) * y;
    float right  = rb.inR + (rb.outR - rb.inR) * y;
    float top    = rb.inT + (rb.outT - rb.inT) * y;
    float bottom = rb.inB + (rb.outB - rb.inB) * y;

    outPt.x = static_cast<LONG>(std::lround(left + (right - left) * x));
    outPt.y = static_cast<LONG>(std::lround(bottom - (bottom - top) * z));
    outScale = 0.55f + 0.65f * y;
}
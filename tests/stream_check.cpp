// Liest die Hände des Hand-Stabilisators wie ein fremdes Programm: nur mit der Schnittstelle, ohne den Rest.
#include "../src/stabil/hand_stream.h"

#include <cmath>
#include <cstdio>

int main(int, char** arguments) {
    hand_stream::Reader reader;
    int reads = 0, both = 0, kinds[4] = {};
    float before[2][3] = {}, largest = 0;
    bool had[2] = {};
    for (const int64_t end = hand_stream::now() + 5000000; hand_stream::now() < end; Sleep(10)) {
        hand_stream::Data data;
        if (!reader.read(10, data)) continue;
        ++reads;
        both += data.hands[0].source && data.hands[1].source;
        for (int side = 0; side < 2; ++side) {
            const hand_stream::Hand& h = data.hands[side];
            ++kinds[h.source & 3];
            if (h.source && had[side]) largest = std::fmax(largest, std::hypot(h.palm[0] - before[side][0], h.palm[1] - before[side][1], h.palm[2] - before[side][2]));
            for (int i = 0; i < 3; ++i) before[side][i] = h.palm[i];
            had[side] = h.source != 0;
        }
    }
    FILE* out = std::fopen(arguments[1], "w");
    std::fprintf(out, "Lesungen %d, beide %d, gemessen %d, Unterarm %d, ueberbrueckt %d, Schritt %.1f mm\n", reads, both, kinds[1], kinds[2], kinds[3], largest * 1000);
    std::fclose(out);
    return 0;
}

// 삼국지14 DLSS — x64 명령어 길이 해석기 (함수 첫머리 옮기기용, 자주 나오는 명령만)
// 운영체제와 무관한 순수 코드라 작업 공간에서 바로 시험할 수 있음 (x64len_test.cpp)
#pragma once
#include <cstdint>
#include <cstring>

struct X64Insn {
    int len = 0;
    int ripDispOff = -1;   // RIP 기준 주소(disp32)가 있으면 명령 안 위치
    int relOff = -1;       // 상대 분기 값 위치
    int relSize = 0;       // 1 또는 4
    // 0 보통, 1 jmp 상대, 2 call 상대, 3 조건 분기 상대, 4 ret, 5 int3, 6 간접 jmp/call(FF /2,/3,/4,/5)
    int kind = 0;
    uint8_t op = 0, op2 = 0;  // 주 명령 바이트 (0F 이면 op2 사용)
};

// 성공하면 true. 모르는 명령이면 false (그러면 걸지 않음)
static inline bool X64Decode(const uint8_t *p0, X64Insn &d) {
    d = X64Insn();
    const uint8_t *p = p0;
    bool opsz = false, rexw = false;
    for (int i = 0; i < 4; i++) {
        uint8_t b = *p;
        if (b == 0x66) { opsz = true; p++; }
        else if (b == 0x67 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x3E || b == 0x26 || b == 0x36 ||
                 b == 0x64 || b == 0x65 || b == 0xF0) p++;
        else break;
    }
    if ((*p & 0xF0) == 0x40) { rexw = (*p & 8) != 0; p++; }
    uint8_t op = *p++;
    d.op = op;
    bool modrm = false;
    int imm = 0;
    if (op == 0x0F) {
        uint8_t op2 = *p++;
        d.op2 = op2;
        if (op2 == 0x38) { p++; modrm = true; }
        else if (op2 == 0x3A) { p++; modrm = true; imm = 1; }
        else if (op2 >= 0x80 && op2 <= 0x8F) {
            d.kind = 3; d.relOff = (int)(p - p0); d.relSize = 4; p += 4; d.len = (int)(p - p0); return true;
        } else if (op2 == 0x05 || op2 == 0x0B || op2 == 0xA2 || op2 == 0x31) {
        } else if (op2 == 0x70 || op2 == 0x71 || op2 == 0x72 || op2 == 0x73 || op2 == 0xA4 || op2 == 0xAC ||
                   op2 == 0xBA || op2 == 0xC2 || op2 == 0xC4 || op2 == 0xC5 || op2 == 0xC6) {
            modrm = true; imm = 1;
        } else if ((op2 >= 0x10 && op2 <= 0x17) || (op2 >= 0x18 && op2 <= 0x1F) || (op2 >= 0x28 && op2 <= 0x2F) ||
                   (op2 >= 0x40 && op2 <= 0x4F) || (op2 >= 0x50 && op2 <= 0x6F) || (op2 >= 0x74 && op2 <= 0x76) ||
                   op2 == 0x7E || op2 == 0x7F || (op2 >= 0x90 && op2 <= 0x9F) || op2 == 0xA3 || op2 == 0xAB ||
                   op2 == 0xAF || op2 == 0xB0 || op2 == 0xB1 || op2 == 0xB3 || op2 == 0xB6 || op2 == 0xB7 ||
                   op2 == 0xBB || (op2 >= 0xBC && op2 <= 0xBF) || op2 == 0xC0 || op2 == 0xC1 ||
                   (op2 >= 0xD0 && op2 <= 0xFE)) {
            modrm = true;
        } else return false;
    } else if (op < 0x40) {
        int lo = op & 7;
        if (op == 0x0F) return false;
        if (lo < 4) modrm = true;
        else if (lo == 4) imm = 1;
        else if (lo == 5) imm = opsz ? 2 : 4;
        else return false;  // 06/07/0E/16/17/1E/1F/27/2F/37/3F: x64 에서 없음 또는 접두어
    } else if (op >= 0x50 && op <= 0x5F) {
    } else if (op == 0x63) modrm = true;
    else if (op == 0x68) imm = 4;
    else if (op == 0x6A) imm = 1;
    else if (op == 0x69) { modrm = true; imm = opsz ? 2 : 4; }
    else if (op == 0x6B) { modrm = true; imm = 1; }
    else if (op >= 0x70 && op <= 0x7F) {
        d.kind = 3; d.relOff = (int)(p - p0); d.relSize = 1; p += 1; d.len = (int)(p - p0); return true;
    } else if (op == 0x80 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6) { modrm = true; imm = 1; }
    else if (op == 0x81 || op == 0xC7) { modrm = true; imm = opsz ? 2 : 4; }
    else if (op >= 0x84 && op <= 0x8F) modrm = true;
    else if (op >= 0x90 && op <= 0x99) {
    } else if (op == 0xA8) imm = 1;
    else if (op == 0xA9) imm = opsz ? 2 : 4;
    else if (op >= 0xB0 && op <= 0xB7) imm = 1;
    else if (op >= 0xB8 && op <= 0xBF) imm = rexw ? 8 : (opsz ? 2 : 4);
    else if (op == 0xC2) { imm = 2; d.kind = 4; }
    else if (op == 0xC3) d.kind = 4;
    else if (op == 0xCC) d.kind = 5;
    else if (op >= 0xD0 && op <= 0xD3) modrm = true;
    else if (op == 0xE8) { d.kind = 2; d.relOff = (int)(p - p0); d.relSize = 4; p += 4; d.len = (int)(p - p0); return true; }
    else if (op == 0xE9) { d.kind = 1; d.relOff = (int)(p - p0); d.relSize = 4; p += 4; d.len = (int)(p - p0); return true; }
    else if (op == 0xEB) { d.kind = 1; d.relOff = (int)(p - p0); d.relSize = 1; p += 1; d.len = (int)(p - p0); return true; }
    else if (op == 0xF6 || op == 0xF7) {
        modrm = true;
        uint8_t reg = (*p >> 3) & 7;
        if (reg == 0 || reg == 1) imm = (op == 0xF6) ? 1 : (opsz ? 2 : 4);
    } else if (op == 0xFE || op == 0xFF) modrm = true;
    else return false;

    if (modrm) {
        uint8_t m = *p++;
        int mod = m >> 6, rm = m & 7;
        if (mod != 3 && rm == 4) {
            uint8_t sib = *p++;
            if (mod == 0 && (sib & 7) == 5) p += 4;
        }
        if (mod == 0 && rm == 5) { d.ripDispOff = (int)(p - p0); p += 4; }
        else if (mod == 1) p += 1;
        else if (mod == 2) p += 4;
        if (op == 0xFF) {
            int reg = (m >> 3) & 7;
            if (reg >= 2 && reg <= 5) d.kind = 6;
        }
    }
    p += imm;
    d.len = (int)(p - p0);
    return d.len > 0 && d.len <= 15;
}

// 함수 첫머리 need 바이트 이상을 tramp 로 옮겨 적음. tramp 주소는 원래 자리와 ±2GB 안이어야 함.
// 성공하면 옮긴 원본 바이트 수(=덮어쓸 길이 이상)를 돌려주고, *outLen 에 trampoline 길이(되돌아가는 jmp 포함).
// 실패면 0, why 에 까닭.
static inline int X64Relocate(const uint8_t *src, uint8_t *tramp, int need, int *outLen, const char **why) {
    int off = 0, t = 0;
    *why = "";
    while (off < need) {
        X64Insn d;
        if (!X64Decode(src + off, d)) { *why = "모르는 명령"; return 0; }
        const uint8_t *s = src + off;
        uint8_t *o = tramp + t;
        int64_t srcNext = (int64_t)(intptr_t)(s + d.len);
        if (d.kind == 4 || d.kind == 5) { *why = "함수가 너무 짧음(ret/int3)"; return 0; }
        if (d.kind == 1 || d.kind == 2 || d.kind == 3) {
            int64_t rel = d.relSize == 1 ? (int64_t)(int8_t)s[d.relOff] : (int64_t)*(const int32_t *)(s + d.relOff);
            int64_t dst = srcNext + rel;
            if (dst > (int64_t)(intptr_t)src && dst < (int64_t)(intptr_t)(src + need + 15)) { *why = "옮길 자리 안으로 가는 분기"; return 0; }
            if (d.kind == 1) {  // jmp → E9 rel32
                o[0] = 0xE9;
                int64_t r = dst - ((int64_t)(intptr_t)o + 5);
                if (r != (int32_t)r) { *why = "분기 거리 초과"; return 0; }
                *(int32_t *)(o + 1) = (int32_t)r; t += 5;
            } else if (d.kind == 2) {  // call → E8 rel32
                o[0] = 0xE8;
                int64_t r = dst - ((int64_t)(intptr_t)o + 5);
                if (r != (int32_t)r) { *why = "분기 거리 초과"; return 0; }
                *(int32_t *)(o + 1) = (int32_t)r; t += 5;
            } else {  // jcc → 0F 8x rel32
                uint8_t cc = d.relSize == 1 ? (uint8_t)(s[d.relOff - 1] & 0x0F) : (uint8_t)(s[d.relOff - 1] & 0x0F);
                o[0] = 0x0F; o[1] = (uint8_t)(0x80 | cc);
                int64_t r = dst - ((int64_t)(intptr_t)o + 6);
                if (r != (int32_t)r) { *why = "분기 거리 초과"; return 0; }
                *(int32_t *)(o + 2) = (int32_t)r; t += 6;
            }
            off += d.len;
            continue;
        }
        memcpy(o, s, d.len);
        if (d.ripDispOff >= 0) {
            int64_t disp = *(const int32_t *)(s + d.ripDispOff);
            int64_t abs = srcNext + disp;
            int64_t nd = abs - ((int64_t)(intptr_t)o + d.len);
            if (nd != (int32_t)nd) { *why = "RIP 거리 초과"; return 0; }
            *(int32_t *)(o + d.ripDispOff) = (int32_t)nd;
        }
        t += d.len;
        off += d.len;
        if (d.kind == 6 && off < need) { *why = "간접 분기 뒤로 자리가 모자람"; return 0; }
    }
    // 원래 자리 다음으로 되돌아감
    uint8_t *o = tramp + t;
    o[0] = 0xE9;
    int64_t r = (int64_t)(intptr_t)(src + off) - ((int64_t)(intptr_t)o + 5);
    if (r != (int32_t)r) { *why = "되돌아가는 거리 초과"; return 0; }
    *(int32_t *)(o + 1) = (int32_t)r;
    t += 5;
    *outLen = t;
    return off;
}

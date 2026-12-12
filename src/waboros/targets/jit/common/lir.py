"""The LIR vocabulary (S0019): every non-SIMD operation selector of the D39 call interface and of
the low layer (S0011), defined once. One `IntEnum` per family, numbered from 0 in wasm opcode
order, so the number is the contract and a backend's table is a dense tuple indexed by the member
(the C core ports each family as one enum with the same names and values). SIMD keeps the wasm
opcode `0xFD000 + sub` as its selector; the v128 globals are `V128_GLOBAL_GET` / `_SET`.

A backend keeps its sets and maps of members as module-level constants: an inline tuple of members
is rebuilt on every call (S0019, "Why IntEnum")."""

from enum import IntEnum


class Cond(IntEnum):  # integer conditions: cmp_set, cmp_branch, select_cmp, ll_jcmp(_imm)
    EQ = 0
    NE = 1
    LT_S = 2
    LT_U = 3
    GT_S = 4
    GT_U = 5
    LE_S = 6
    LE_U = 7
    GE_S = 8
    GE_U = 9


class FCond(IntEnum):  # float conditions: fcmp_set (ordered, but NE: true on NaN)
    EQ = 0
    NE = 1
    LT = 2
    GT = 3
    LE = 4
    GE = 5


class BinOp(IntEnum):
    ADD = 0
    SUB = 1
    MUL = 2
    AND = 3
    OR = 4
    XOR = 5
    SHL = 6
    SHR_S = 7
    SHR_U = 8
    ROTL = 9
    ROTR = 10


class DivOp(IntEnum):  # divrem
    DIV_S = 0
    DIV_U = 1
    REM_S = 2
    REM_U = 3


class UnOp(IntEnum):
    CLZ = 0
    CTZ = 1
    POPCNT = 2
    EXTEND8_S = 3
    EXTEND16_S = 4
    SEXT32 = 5  # i64.extend32_s, i64.extend_i32_s: the low 32 bits sign-extended to 64
    ZEXT32 = 6  # i32.wrap_i64, i64.extend_i32_u: the low 32 bits zero-extended (S0019 Q3)


class FBinOp(IntEnum):
    ADD = 0
    SUB = 1
    MUL = 2
    DIV = 3
    MIN = 4
    MAX = 5
    COPYSIGN = 6


class FUnOp(IntEnum):
    ABS = 0
    NEG = 1
    CEIL = 2
    FLOOR = 3
    TRUNC = 4
    NEAREST = 5
    SQRT = 6


class Conv(IntEnum):  # the wasm conversions by their names, in opcode order (0xA8-0xBB, 0xFC00-07)
    I32_TRUNC_F32_S = 0
    I32_TRUNC_F32_U = 1
    I32_TRUNC_F64_S = 2
    I32_TRUNC_F64_U = 3
    I64_TRUNC_F32_S = 4
    I64_TRUNC_F32_U = 5
    I64_TRUNC_F64_S = 6
    I64_TRUNC_F64_U = 7
    F32_CONVERT_I32_S = 8
    F32_CONVERT_I32_U = 9
    F32_CONVERT_I64_S = 10
    F32_CONVERT_I64_U = 11
    F32_DEMOTE_F64 = 12
    F64_CONVERT_I32_S = 13
    F64_CONVERT_I32_U = 14
    F64_CONVERT_I64_S = 15
    F64_CONVERT_I64_U = 16
    F64_PROMOTE_F32 = 17
    I32_TRUNC_SAT_F32_S = 18
    I32_TRUNC_SAT_F32_U = 19
    I32_TRUNC_SAT_F64_S = 20
    I32_TRUNC_SAT_F64_U = 21
    I64_TRUNC_SAT_F32_S = 22
    I64_TRUNC_SAT_F32_U = 23
    I64_TRUNC_SAT_F64_S = 24
    I64_TRUNC_SAT_F64_U = 25


class WideOp(IntEnum):  # wide arithmetic (S0008)
    ADD128 = 0
    SUB128 = 1
    MUL_WIDE_S = 2
    MUL_WIDE_U = 3


_C = Cond
# x c y == y SWAP[c] x, and not (x c y) == x NEGATE[c] y; indexed by Cond
SWAP: tuple[Cond, ...] = (_C.EQ, _C.NE, _C.GT_S, _C.GT_U, _C.LT_S, _C.LT_U, _C.GE_S, _C.GE_U,
                          _C.LE_S, _C.LE_U)  # fmt: skip
NEGATE: tuple[Cond, ...] = (_C.NE, _C.EQ, _C.GE_S, _C.GE_U, _C.LE_S, _C.LE_U, _C.GT_S, _C.GT_U,
                            _C.LT_S, _C.LT_U)  # fmt: skip

I32, I64, F32, F64 = 0x7F, 0x7E, 0x7D, 0x7C  # wasm value types
_CONV_TYPES = {"I32": I32, "I64": I64, "F32": F32, "F64": F64}


def _conv(c: Conv) -> tuple[int, int, bool, bool]:
    parts = c.name.split("_")  # e.g. I32 TRUNC SAT F64 U, F64 PROMOTE F32
    return (_CONV_TYPES[parts[0]], _CONV_TYPES[parts[-2] if len(parts[-1]) == 1 else parts[-1]],
            parts[-1] == "S", parts[2] == "SAT")  # fmt: skip


# Conv -> (destination type, source type, signed, saturating); signed is False for demote/promote
CONV: tuple[tuple[int, int, bool, bool], ...] = tuple(_conv(c) for c in Conv)

V128_GLOBAL_GET, V128_GLOBAL_SET = 0x23, 0x24  # the `simd` selectors outside 0xFD000 + sub (Q7)

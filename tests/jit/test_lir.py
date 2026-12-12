"""S0019: the LIR vocabulary (`jit/common/lir.py`). The core's opcode tables use every member of
each family and follow wasm's numbering; each backend's tables hold the base commit's entries
(3ffe7ed), one by one, and cover their family exactly, with distinct entries; SWAP and NEGATE are
involutions with the right meaning; CONV agrees with the validator's types and the wasm names."""

import itertools
from collections.abc import Collection
from enum import IntEnum

import pytest

from tests.sljit import LIB
from waboros.frontend.validate import OPSIG
from waboros.targets.jit.aarch64 import backend as a64
from waboros.targets.jit.common import compiler as core
from waboros.targets.jit.common.lir import (
    CONV,
    NEGATE,
    SWAP,
    BinOp,
    Cond,
    Conv,
    DivOp,
    FBinOp,
    FCond,
    FUnOp,
    UnOp,
)
from waboros.targets.jit.x86_64 import backend as x86

B, FB, FU = BinOp, FBinOp, FUnOp


def _holds(c: Cond, a: int, b: int, bits: int = 8) -> bool:
    """The meaning of a condition, read from its name (test only)."""
    rel, _, sign = c.name.lower().partition("_")
    if sign == "s":
        a, b = a - ((a >> (bits - 1)) << bits), b - ((b >> (bits - 1)) << bits)
    return {"eq": a == b, "ne": a != b, "lt": a < b, "gt": a > b, "le": a <= b, "ge": a >= b}[rel]


VALUES = (0, 1, 2, 0x7F, 0x80, 0xFE, 0xFF)


def test_numbering():
    for fam in (Cond, FCond, BinOp, DivOp, UnOp, FBinOp, FUnOp, Conv):
        assert [int(m) for m in fam] == list(range(len(fam)))


def test_core_tables_follow_wasm():
    assert {o: c for o, (c, w) in core.CMPS.items() if not w} == {0x46 + c: c for c in Cond}
    assert core.CMPS[0x46] == (Cond.EQ, False) and core.CMPS[0x5A] == (Cond.GE_U, True)
    assert core.BINOPS[0x6A] == (B.ADD, False) and core.BINOPS[0x8A] == (B.ROTR, True)
    assert core.BINOPS[0x71] == (B.AND, False) and core.BINOPS[0x6C] == (B.MUL, False)
    assert core.DIVOPS[0x6D] == (DivOp.DIV_S, False) and core.DIVOPS[0x82] == (DivOp.REM_U, True)
    assert core.FCMPS[0x5B] == (FCond.EQ, False) and core.FCMPS[0x66] == (FCond.GE, True)
    assert core.FUNOPS[0x8B] == (FU.ABS, False) and core.FUNOPS[0x9F] == (FU.SQRT, True)
    assert core.FBINOPS[0x92] == (FB.ADD, False) and core.FBINOPS[0xA6] == (FB.COPYSIGN, True)
    # Q3: one member each for the two sign- and zero-extensions of the low 32 bits
    assert {o: c for o, (c, _) in core.UNOPS.items() if c in (UnOp.SEXT32, UnOp.ZEXT32)} == {
        0xA7: UnOp.ZEXT32,
        0xAD: UnOp.ZEXT32,
        0xAC: UnOp.SEXT32,
        0xC4: UnOp.SEXT32,
    }
    # every member is reached, in both widths where wasm has both
    for table, fam in ((core.CMPS, Cond), (core.BINOPS, BinOp), (core.DIVOPS, DivOp),
                       (core.FCMPS, FCond), (core.FUNOPS, FUnOp), (core.FBINOPS, FBinOp),
                       (core.UNOPS, UnOp)):  # fmt: skip
        assert {c for c, _ in table.values()} == set(fam)
    assert sorted(core.CONVERTS.values()) == list(Conv)
    assert set(core.BINOPS).isdisjoint(core.DIVOPS)
    assert set(core.BINOPS) | set(core.DIVOPS) == {*range(0x6A, 0x79), *range(0x7C, 0x8B)}


def test_swap_negate():
    for c in Cond:
        assert SWAP[SWAP[c]] == c and NEGATE[NEGATE[c]] == c
        for a, b in itertools.product(VALUES, VALUES):
            assert _holds(SWAP[c], b, a) == _holds(c, a, b)
            assert _holds(NEGATE[c], a, b) == (not _holds(c, a, b))


def test_conv_agrees_with_wasm():
    names = {"i32": 0x7F, "i64": 0x7E, "f32": 0x7D, "f64": 0x7C}
    for op, c in core.CONVERTS.items():
        dst, src, signed, sat = CONV[c]
        assert OPSIG[op] == ((src,), dst), c
        wasm = c.name.lower().replace("_", ".", 1)  # e.g. i32.trunc_sat_f64_u
        rt, rest = wasm.split(".")
        parts = rest.split("_")
        assert names[rt] == dst and (sat == (parts[1] == "sat"))
        assert names[parts[-2] if parts[-1] in "su" else parts[-1]] == src
        assert signed == (parts[-1] == "s")
        assert sat == (op >= 0xFC00)


def _exact(*tables: Collection[IntEnum] | IntEnum, family: type[IntEnum]) -> None:
    """The tables' keys and single members cover `family` exactly, each once."""
    keys = [k for t in tables for k in (t if isinstance(t, Collection) else (t,))]
    assert len(keys) == len(set(keys)) and set(keys) == set(family)


def test_x86_64_tables():
    # the meaning of every entry, as the base commit's string tables had it (3ffe7ed)
    assert x86.CC == ("e", "ne", "l", "b", "g", "a", "le", "be", "ge", "ae")
    assert x86.SHIFTS == {B.SHL: "shl", B.SHR_S: "sar", B.SHR_U: "shr", B.ROTL: "rol",
                          B.ROTR: "ror"}  # fmt: skip
    assert x86.ALU_OF == {B.ADD: "add", B.SUB: "sub", B.AND: "and", B.OR: "or", B.XOR: "xor"}
    assert x86.SSE_OF == {FB.ADD: "add", FB.SUB: "sub", FB.MUL: "mul", FB.DIV: "div",
                          FB.MIN: "min", FB.MAX: "max"}  # fmt: skip
    assert x86.FCC == {FCond.EQ: "e", FCond.NE: "ne", FCond.GT: "a", FCond.GE: "ae"}
    assert len(x86.CC) == len(Cond) == len(set(x86.CC))
    _exact(x86.SHIFTS, x86.ALU_OF, B.MUL, family=BinOp)
    _exact(x86.SSE_OF, FB.COPYSIGN, family=FBinOp)
    _exact(x86.ABS_NEG, FU.SQRT, FU.NEAREST, FU.FLOOR, FU.CEIL, FU.TRUNC, family=FUnOp)
    assert set(x86.FCC) == {FCond.EQ, FCond.NE, FCond.GT, FCond.GE}  # lt, le: swapped first
    assert x86.DIV_SIGNED == {DivOp.DIV_S, DivOp.REM_S}
    assert x86.DIV_REM == {DivOp.REM_S, DivOp.REM_U}
    _exact(x86.CLZ_CTZ, x86.EXTEND8_16, UnOp.POPCNT, UnOp.SEXT32, UnOp.ZEXT32, family=UnOp)
    inverse = {"e": "ne", "l": "ge", "b": "ae", "g": "le", "a": "be"}
    inverse |= {v: k for k, v in inverse.items()}
    for c in Cond:  # x86 condition codes come in inverse pairs (Intel SDM, Jcc)
        assert x86.CC[NEGATE[c]] == inverse[x86.CC[c]]


def test_aarch64_tables():
    assert a64.CC == ("eq", "ne", "lt", "lo", "gt", "hi", "le", "ls", "ge", "hs")
    assert a64.LOGIC == {B.AND: "and", B.OR: "orr", B.XOR: "eor"}
    assert a64.SHIFTS == {B.SHL: "lslv", B.SHR_S: "asrv", B.SHR_U: "lsrv", B.ROTR: "rorv"}
    assert a64.ADDSUB_OF == {B.ADD: "add", B.SUB: "sub"}
    assert a64.FLIP == {B.ADD: "sub", B.SUB: "add"}
    assert a64.FP2_OF == {FB.ADD: "add", FB.SUB: "sub", FB.MUL: "mul", FB.DIV: "div",
                          FB.MIN: "min", FB.MAX: "max"}  # fmt: skip
    assert a64.FP1_OF == {FU.CEIL: "frintp", FU.FLOOR: "frintm", FU.TRUNC: "frintz",
                          FU.NEAREST: "frintn", FU.SQRT: "sqrt"}  # fmt: skip
    assert a64.FCC == ("eq", "ne", "mi", "gt", "ls", "ge")  # EQ NE LT GT LE GE
    assert len(a64.CC) == len(Cond) == len(set(a64.CC))
    assert len(a64.FCC) == len(FCond) == len(set(a64.FCC))
    _exact(a64.LOGIC, a64.SHIFTS, a64.ADDSUB_OF, B.MUL, B.ROTL, family=BinOp)
    assert {a64.ADDSUB_OF[k]: a64.FLIP[k] for k in a64.FLIP} == {"add": "sub", "sub": "add"}
    _exact(a64.FP2_OF, FB.COPYSIGN, family=FBinOp)
    _exact(a64.FP1_OF, a64.ABS_NEG, family=FUnOp)
    assert a64.SHR == {B.SHR_S, B.SHR_U}
    _exact(a64.EXTEND8_16, UnOp.CLZ, UnOp.CTZ, UnOp.POPCNT, UnOp.SEXT32, UnOp.ZEXT32, family=UnOp)
    inverse = {"eq": "ne", "lt": "ge", "lo": "hs", "gt": "le", "hi": "ls"}
    inverse |= {v: k for k, v in inverse.items()}
    for c in Cond:  # A64 conditions come in inverse pairs (Arm ARM C1.2.4)
        assert a64.CC[NEGATE[c]] == inverse[a64.CC[c]]


@pytest.mark.skipif(LIB is None, reason="no native/ library (S0016)")
def test_sljit_tables():
    from tests.sljit import backend as sl

    assert sl.COND == ("EQUAL", "NOT_EQUAL", "SIG_LESS", "LESS", "SIG_GREATER", "GREATER",
                       "SIG_LESS_EQUAL", "LESS_EQUAL", "SIG_GREATER_EQUAL",
                       "GREATER_EQUAL")  # fmt: skip
    assert sl.FCOND == ("ORDERED_EQUAL", "UNORDERED_OR_NOT_EQUAL", "ORDERED_LESS",
                        "ORDERED_GREATER", "ORDERED_LESS_EQUAL",
                        "ORDERED_GREATER_EQUAL")  # fmt: skip
    assert sl.BIN == ("ADD", "SUB", "MUL", "AND", "OR", "XOR", "MSHL", "MASHR", "MLSHR", "ROTL",
                      "ROTR")  # fmt: skip
    assert sl.FOP == {FB.ADD: "ADD_F64", FB.SUB: "SUB_F64", FB.MUL: "MUL_F64",
                      FB.DIV: "DIV_F64"}  # fmt: skip
    assert len(sl.COND) == len(Cond) == len(set(sl.COND))
    assert len(sl.FCOND) == len(FCond) == len(set(sl.FCOND))
    assert len(sl.BIN) == len(BinOp) == len(set(sl.BIN))
    _exact(sl.FOP, FB.MIN, FB.MAX, FB.COPYSIGN, family=FBinOp)
    assert sl.DIV_SIGNED == {DivOp.DIV_S, DivOp.REM_S}
    assert sl.DIV_REM == {DivOp.REM_S, DivOp.REM_U}
    for c in Cond:  # sljit numbers a condition and its inverse as 2k, 2k + 1 (sljitLir.h)
        assert sl.g(sl.COND[NEGATE[c]]) == sl.g(sl.COND[c]) ^ 1
    assert sl.g(sl.FCOND[FCond.NE]) == sl.g(sl.FCOND[FCond.EQ]) ^ 1
    for bits in (32, 64):
        edge = (0, 1, 2, (1 << bits - 1) - 1, 1 << bits - 1, (1 << bits) - 2, (1 << bits) - 1)
        for c in Cond:
            for a, b in itertools.product(edge, edge):
                holds = sl._holds(c, a, b, bits == 64)  # pyright: ignore[reportPrivateUsage]
                assert holds == _holds(c, a, b, bits)

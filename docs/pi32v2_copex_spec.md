# PI32v2 (`AC791N` / `WL82`) `copex` Instruction Specification

> Hardware-verified on a real JieLi **AC791N (`WL82`, PI32v2 `r3`)** chip (Xiaodu PCB) and cross-checked against `math_fast_funtion.c.o` and `pi32v2-isa/isa/pi32v2.toml`.

## 1. Instruction Encoding & Semantics

| Field | Value |
| :--- | :--- |
| **ID** | `copex.ppi` |
| **Assembly Syntax** | `{r} = copex({s}) ({n})` |
| **Encoding (two 16-bit LE halfwords)** | `hw0 = 0xE1FF` (`ff e1`), `hw1 = (r_pair << 13) \| (s_pair << 9) \| n` |
| **Operands** | `r`, `s`: 64-bit aligned GPR pairs `(r_even, r_odd)` = `(lo, hi)`; `n`: 8-bit immediate (`mode = n & 31`, upper bits `n & 0xE0` ignored) |
| **Side Effects** | Writes only destination register pair `(r_lo, r_hi)`; preserves low PSR flags; does not trap on any `mode 0..31` |

### Key Architectural Takeaways
1. **`copex` is AC791N's hardware CORDIC & single-precision FPU coprocessor.**
2. **Bit 4 (`mode & 16`) selects Fixed-Point (`0..10`) vs. IEEE-754 Single-Precision Float (`16..26`)** for the 11 core math functions.
3. **Modes `11..14` (mirrored identically at `27..30`)** are 4 single-output IEEE-754 float arithmetic/conversion primitives (`fadd`, `fsub`, `fptosi`, `sitofp`); they write only `r_lo` and copy `s_hi` unchanged into `r_hi`.
4. **Non-commutative operand order warning**:
   - `m=12 / 28` (`sub_float`): computes **`r_lo = s_hi - s_lo`** (`odd - even`), **not** `even - odd`.
   - `m=10 / 26` (`div_fix` / `div_float`): computes **`r_lo = s_hi / s_lo`** (`odd / even`), **not** `even / odd`.
5. **Uncompensated CORDIC gain constants**:
   - Circular CORDIC gain: $K_c = \prod_{i} \sqrt{1 + 2^{-2i}} \approx 1.646760258$ ($1 / K_c \approx 0.607252935$)
   - Hyperbolic CORDIC gain: $K_h = \prod_{i} \sqrt{1 - 2^{-2i}} \approx 0.828159361$ ($1 / K_h \approx 1.207497068$)

---

## 2. Complete 32-Mode Table (`mode = 0..31`)

Convention: input `x = s_lo` (even), `y = s_hi` (odd); output `(r_lo, r_hi)`.

| `mode & 15` | Fixed-Point (`0..15`) | Float (`16..31`) | Operation & Exact Output Format |
| :---: | :--- | :--- | :--- |
| **0** | `0`: `cos_fix` / `sin_fix` | `16`: `cos_float` / `sin_float` | `lo = cos(π·x)`, `hi = sin(π·x)`. Input angle `x` is normalized by $\pi$ (excludes $\pi$). `m=0` outputs Q29 (`1.0 = 0x20000000`); `m=16` outputs IEEE-754 `float`. |
| **1** | `1`: `angle_fix` | `17`: `hypot+atan2_float` | `m=1`: `lo = atan2(y, x) / π` (Q29), `hi = 29` (`0x1d`). `m=17`: `lo = hypot(x, y) · K_c`, `hi = atan2(y, x) / π` (both `float`). |
| **2** | `2`: `complex_abs_fix` | `18`: alias of `17` | `m=2`: `lo = hypot(x, y) · K_c` mantissa, `hi = q` shift exponent (`data_q_struct`). `m=18` is bit-identical to `m=17`. |
| **3** | `3`: `cosh_fix` / `sinh_fix` | `19`: `cosh_float` / `sinh_float` | `lo = cosh(x)`, `hi = sinh(x)`. `m=3` outputs Q29 (`1.0 = 0x20000000`); `m=19` outputs IEEE-754 `float`. |
| **4** | `4`: `atanh_fix` | `20`: `SDS+atanh_float` | `m=4`: `lo = atanh(y / x)` (Q29), `hi = 29` (`0x1d`). `m=20`: `lo = sqrt(x² - y²) · K_h`, `hi = atanh(y / x)` (both `float`). |
| **5** | `5`: `complex_dqdt_fix` | `21`: alias of `20` | `m=5`: `lo = sqrt(x² - y²) · K_h` mantissa, `hi = q` shift exponent. `m=21` is bit-identical to `m=20`. |
| **6** | `6`: `exp_fix` | `22`: `exp_float` | `lo = exp(x)`. `m=6`: `lo` mantissa, `hi = q` shift (`x = Q24(1.0)` → `0x2b7e14f2 / 2^28 = 2.7182818`). `m=22`: `lo = expf(x)` (`1.0f` → `0x402df853 = 2.718282f`). |
| **7** | `7`: `ln_fix` | `23`: `ln_float` | `lo = ln(x)`. `m=7`: Q24 output (`hi = 24 = 0x18`). `m=23`: `lo = logf(x)` (`1.0f` → `0.0f`). |
| **8** | `8`: `root_fix` | `24`: `root_float` | `lo = sqrt(x) · K_h`. `m=8`: `(mantissa, q)`. `m=24`: `float` (`1.0f` → `0x3f540240 = 0.8281593f`); caller multiplies by `1 / K_h` to obtain $\sqrt{x}$. |
| **9** | `9`: `mul_fix` | `25`: `mul_float` | `lo = x * y`. `m=9`: `(mantissa, q)`. `m=25`: IEEE-754 `float` (`1.0f * 0.5f = 0.5f`). |
| **10** | `10`: `div_fix` | `26`: `div_float` | **`lo = y / x`** (`hi / lo`). `m=10`: `(mantissa, q)`. `m=26`: IEEE-754 `float` (`0.5f / 1.0f = 0.5f`). |
| **11** | `11`: `add_float` | `27`: alias of `11` | `lo = (float)x + (float)y`, `hi = s_hi` (pass-through). |
| **12** | `12`: `sub_float` | `28`: alias of `12` | **`lo = (float)y - (float)x`** (`hi - lo`), `hi = s_hi` (pass-through). |
| **13** | `13`: `float_to_int` | `29`: alias of `13` | `lo = (int32_t)(float)x`, `hi = s_hi` (pass-through). |
| **14** | `14`: `int_to_float` | `30`: alias of `14` | `lo = (float)(int32_t)x`, `hi = s_hi` (pass-through). |
| **15** | `15`: undefined / default | `31`: undefined / default | Uninitialized hyperbolic CORDIC fallthrough (see Section 3). |

---

## 3. Root Cause of `mode 15` / `mode 31` "Hidden State"

Previous hardware probing in `pi32v2-isa` (`hw/fm1-2026-10-24-v5` & `app3`) observed that `mode 15` produced slightly different outputs for identical register/flag inputs even after restoring destination registers and inserting 128 `nop`s, yet repeated deterministically across identical post-reset call sequences.

Comparing the silicon output of `mode 15` and `mode 31` against the hyperbolic CORDIC gain $K_h \approx 0.828159361$:

| Input `(s_lo, s_hi)` | Ideal `(s_lo · K_h, s_hi · K_h)` | Measured `m=15` `(r_lo, r_hi)` | Measured `m=31` `(r_lo, r_hi)` |
| :--- | :--- | :--- | :--- |
| `(0x01000000, 0x00000001)` | `0x00d40240 / 0x00000000` | `0x00d4023e / 0x00000001` | `0x00d4023e / 0x00000001` |
| `(0x00c00000, 0x00000001)` | `0x009f01b0 / 0x00000000` | `0x009f01ae / 0x00000002` | `0x009f01ae / 0x00000002` |
| `(0x10000000, 0x08000000)` | `0x0d402407 / 0x06a01203` | `0x0d4023fe / 0x06a011ec` | `0x0d40240a / 0x06a01206` |
| `(0x3f800000, 0x3f000000)` | `0x34968efe / 0x342c8dde` | `0x34968f5b / 0x342c8e3b` | `0x34968ea3 / 0x342c8d84` |

**Conclusion**: `mode 15` and `mode 31` are undefined/unused control slots that fall through to the hyperbolic CORDIC datapath **without clearing or loading the internal angle accumulator register `z`**. Consequently, the hardware rotates `(x, y)` by whatever small residual angle remains in `z` from prior `copex` instructions, scaling `(x, y)` by $K_h$ plus a tiny residual cross-term determined by the prior `copex` history. This fully explains both the non-local history dependence and the exact post-reset reproducibility observed in `pi32v2-isa`.

*(Note: SDK's legacy `math.c.o` uses `4k+3` mode numbers `3, 7, 11, 15, 19, 23, 27` for an older JieLi CORDIC encoding; on AC791N / WL82 silicon, `copex` implements the `math_fast_funtion.c.o` table above.)*

---

## 4. Silicon Verification Data (AC791N)

Test vectors used in `run_copex_probe()` (`src/main.cpp`, serial command `g`):
- `V0 = (0x00000000, 0x00000000)` (zero)
- `V1 = (0x01000000, 0x00000001)` (`Q24(1.0), 1`)
- `V2 = (0x00C00000, 0x00000001)` (`Q23(1.5), 1`)
- `V3 = (0x10000000, 0x08000000)` (`Q29(0.5), Q29(0.25)`)
- `V4 = (0x3F800000, 0x3F000000)` (IEEE-754 `1.0f, 0.5f`)

### Float Mode Numerical Spot-Checks on `V4 = (1.0f, 0.5f)`

| Mode | Operation | Raw Hex Output (`lo / hi`) | Decoded Float | Exact Reference |
| :---: | :--- | :--- | :--- | :--- |
| `11` / `27` | `add_float(1.0, 0.5)` | `3fc00000 / 3f000000` | `1.5` | `1.5` |
| `12` / `28` | `sub_float(0.5 - 1.0)` | `bf000000 / 3f000000` | `-0.5` | `-0.5` |
| `13` / `29` | `float_to_int(1.0f)` | `00000001 / 3f000000` | `1` (int32) | `1` |
| `14` / `30` | `int_to_float(0x3f800000)` | `4e7e0000 / 3f000000` | `1.065353e+09` | `1.065353e+09` |
| `16` | `cos/sin_float(1.0·π)` | `bf800000 / b0800000` | `-1.0 / -1.49e-9` | `-1.0 / 0.0` |
| `17` / `18` | `hypot·K_c / atan2/π` | `3febaa47 / 3e172028` | `1.841134 / 0.1475836` | `1.8411339 / 0.1475836` |
| `19` | `cosh/sinh_float(1.0)` | `3fc583ab / 3f966cfe` | `1.543081 / 1.175201` | `1.5430806 / 1.1752012` |
| `20` / `21` | `SDS·K_h / atanh(0.5)` | `3f379ae1 / 3f0c9f55` | `0.7172070 / 0.5493062` | `0.7172070 / 0.5493061` |
| `22` | `exp_float(1.0)` | `402df853 / 2b7e14f2` | `2.718282` | `2.7182818` |
| `23` | `ln_float(1.0)` | `00000000 / 00000017` | `0.0` | `0.0` |
| `24` | `sqrt_float(1.0)·K_h` | `3f540240 / 00000009` | `0.8281593` | `0.8281594` |
| `25` | `mul_float(1.0, 0.5)` | `3f000000 / 08000008` | `0.5` | `0.5` |
| `26` | `div_float(0.5 / 1.0)` | `3f000000 / fffffff8` | `0.5` | `0.5` |

### Raw 32-Mode Capture Dump

```text
[COPEX] V0=(0,0) V1=(01000000,1) V2=(00C00000,1) V3=(10000000,08000000) V4=(3F800000,3F000000)
m= 0 V0=20000000/00000000 V1=e0000000/00000000 V2=e95f6194/16a09e68 V3=20000000/00000000 V4=00000009/dffffffc
m= 1 V0=00000000/00000000 V1=00000011/0000001d V2=00000011/0000001d V3=04b90147/0000001d V4=07f5b183/0000001d
m= 2 V0=00000000/00000000 V1=0d2c90ad/00000003 V2=13c2d8fd/00000004 V3=0ebaa474/000000ff V4=24d3579d/000000fe
m= 3 V0=20000000/00000000 V1=3160eac9/259b3fbe V2=296e0b8d/1a506b0b V3=20000000/00000000 V4=362d9d0d/2bb7d76d
m= 4 V0=00000000/00000000 V1=fffffffa/0000001d V2=0000003a/0000001d V3=1193eaa0/0000001d V4=23c812a6/0000001d
m= 5 V0=00000000/00000000 V1=06a011ff/00000003 V2=09f01b01/00000004 V3=05bcd709/000000ff V4=04705aa9/000000fe
m= 6 V0=20000000/0000001d V1=2b7e14f2/0000001c V2=21df3b87/0000001c V3=21e5d7a4/00000006 V4=26d165d6/ffffff1e
m= 7 V0=80000000/00000080 V1=0ff14028/00000018 V2=0fa79aa0/00000018 V3=13687aa0/00000018 V4=14c95ccd/00000018
m= 8 V0=00000000/00000000 V1=12bd361d/00000011 V2=103a81c0/00000011 V3=0d402405/0000000e V4=0d32dd34/0000000d
m= 9 V0=00000000/00000000 V1=02000004/00000001 V2=03000006/00000002 V3=02000004/ffffffe2 V4=07d0400b/ffffffdf
m=10 V0=ffffffff/00000080 V1=20000010/00000035 V2=15555550/00000034 V3=20000010/0000001e V4=1fbf7ef0/0000001d
m=11 V0=00000000/00000000 V1=01200000/00000001 V2=01000000/00000001 V3=10000080/08000000 V4=3fc00000/3f000000
m=12 V0=00000000/00000000 V1=80bfffff/00000001 V2=807fffff/00000001 V3=8fffff00/08000000 V4=bf000000/3f000000
m=13 V0=00000000/00000000 V1=00000000/00000001 V2=00000000/00000001 V3=00000000/08000000 V4=00000001/3f000000
m=14 V0=00000000/00000000 V1=4b800000/00000001 V2=4b400000/00000001 V3=4d800000/08000000 V4=4e7e0000/3f000000
m=15 V0=00000000/00000000 V1=00d4023e/00000001 V2=009f01ae/00000002 V3=0d4023fe/06a011ec V4=34968f5b/342c8e3b
m=16 V0=3f800000/30800000 V1=3f800000/30800000 V2=3f800000/30800000 V3=3f800000/30800000 V4=bf800000/b0800000
m=17 V0=00000000/00000000 V1=015945c4/3d9fb386 V2=0126a3f2/3dd1bfb0 V3=1052c90a/36a33000 V4=3febaa47/3e172028
m=18 V0=00000000/00000000 V1=015945c4/3d9fb386 V2=0126a3f2/3dd1bfb0 V3=1052c90a/36a33000 V4=3febaa47/3e172028
m=19 V0=3f800000/b0800000 V1=3f800000/b0800000 V2=3f800000/b0800000 V3=3f800000/b0800000 V4=3fc583ab/3f966cfe
m=20 V0=00000000/00000000 V1=00cd46d1/3e82c579 V2=0095e9b0/3eb17219 V3=0fd40240/377fd000 V4=3f379ae1/3f0c9f55
m=21 V0=00000000/00000000 V1=00cd46d1/3e82c579 V2=0095e9b0/3eb17219 V3=0fd40240/377fd000 V4=3f379ae1/3f0c9f55
m=22 V0=3f800000/1ffffff5 V1=3f800000/1ffffff5 V2=3f800000/1ffffff5 V3=3f800000/1ffffff5 V4=402df853/2b7e14f2
m=23 V0=ff800000/f75660bd V1=40051591/00000017 V2=3fe5585f/00000007 V3=41b6fda8/00000017 V4=00000000/00000017
m=24 V0=00000000/fdd59827 V1=2015e9b0/fffffff5 V2=2001d40e/00000001 V3=2795e9b0/fffffff5 V4=3f540240/00000009
m=25 V0=00000000/00000000 V1=41800001/08000018 V2=41400002/0c000024 V3=58800000/08000008 V4=3f000000/08000008
m=26 V0=7fffffff/00000000 V1=3e800001/fffffff8 V2=3eaaaaac/fffffff4 V3=37800000/fffffff8 V4=3f000000/fffffff8
m=27 V0=00000000/00000000 V1=01200000/00000001 V2=01000000/00000001 V3=10000080/08000000 V4=3fc00000/3f000000
m=28 V0=00000000/00000000 V1=80bfffff/00000001 V2=807fffff/00000001 V3=8fffff00/08000000 V4=bf000000/3f000000
m=29 V0=00000000/00000000 V1=00000000/00000001 V2=00000000/00000001 V3=00000000/08000000 V4=00000001/3f000000
m=30 V0=00000000/00000000 V1=4b800000/00000001 V2=4b400000/00000001 V3=4d800000/08000000 V4=4e7e0000/3f000000
m=31 V0=00000000/00000000 V1=00d4023e/00000001 V2=009f01ae/00000002 V3=0d40240a/06a01206 V4=34968ea3/342c8d84
```

---

## 5. IEEE-754 Edge-Case & Rounding Characterization (AC791N Silicon)

Hardware probing of 34 IEEE-754 edge cases (`[COPEX-IEEE]`) reveals that **`copex`'s float modes implement a simplified DSP floating-point unit (not strict IEEE-754)**:

| Feature | Observed AC791N Hardware Behavior | Evidence from Silicon Capture |
| :--- | :--- | :--- |
| **Negative Zero (`-0.0`)** | **Not recognized as zero** (only `0x00000000` is zero-detected). `0x80000000` is treated as exponent `0` with an implicit leading `1` (`-2^-127`). | `add(-0,-0) -> 0x80800000` (`-2^-126`), `div(1/-0) -> 0xff000000`, `ln(-0) -> 0x3f317216` (`ln 2`) |
| **Subnormals** | Treated as having an implicit leading `1` (neither IEEE-754 subnormal nor FTZ). | `add(sub, sub) -> 0x00800001`, `mul(sub, 2) -> 0x00800001` |
| **Inf & NaN** | **No Inf/NaN special-case logic**; exponent `0xFF` participates in normal arithmetic and wraps/cancels. | `add(Inf,-Inf) -> 0`, `sub(Inf,Inf) -> 0`, `add(qNaN,1) -> 0x00200000`, `mul(Inf,0) -> 0`, `div(Inf/Inf) -> 1.0f` |
| **Division by `+0.0`** | `+x / +0 -> +Inf`, `-x / +0 -> -Inf`, `0 / 0 -> 0x7fffffff` (saturating, not NaN). | `div(1/+0) -> 0x7f800000`, `div(-1/+0) -> 0xff800000`, `div(0/0) -> 0x7fffffff` |
| **`m=13` (`float_to_int`)** | **Rounds via `floor(x + 0.5)` (half toward $+\infty$), NOT C truncate-toward-zero**, with signed 32-bit saturation. | `+1.5 -> +2`, `+2.5 -> +3`, `-1.5 -> -1`, `-1.7 -> -2`, `-2.5 -> -2`, `+1e20 -> 0x7fffffff`, `-1e20 -> 0x80000000` |
| **`m=14` (`int_to_float`)** | **Truncates toward zero** (does not round-to-nearest-even). | `INT_MAX -> 0x4effffff` (not `0x4f000000`), `2^24+1 -> 0x4b800000`, `INT_MIN -> 0xcf000000` |
| **Domain Protection (`m=22/23/24`)** | **None.** `ln` ignores sign bit (`ln(-1) -> 0`); `sqrt(-1)` and `exp(±100)` wrap/overflow without NaN/Inf. | `ln(-1) -> 0`, `sqrt(-1) -> 0x401dd0f2`, `exp(+100) -> 0x2b429f81` |
| **`r_hi` Clobbering** | `m=11..14 / 27..30` preserve `r_hi` verbatim; **`m=22..26` overwrite `r_hi`** with internal fixed-point/exponent scratch values. | `m22(1.0f) hi=0x2b7e14f2`, `m23 hi=0x17`, `m25 hi=0x08000008`, `m26 hi=0xfffffff8` |

---

## 6. Integration Notes for `pi32v2-isa` & `pi32v2-llvm`

- **ISA documentation (`pi32v2-isa`)**: `copex.ppi` can be upgraded from `unpredictable` to `confirmed` for modes `0..14` and `16..30`, documenting `15` and `31` as undefined hyperbolic-CORDIC residual-`z` fallthroughs and recording the DSP-style non-IEEE-754 edge-case rules above.
- **LLVM CodeGen (`pi32v2-llvm`)**:
  - **Do NOT lower default strict IEEE-754 `fadd/fsub/fmul/fdiv/fptosi` to `copex`**: `m=13` rounds via `floor(x + 0.5)` instead of C truncate-toward-zero, and `m=11/12/25/26` do not implement IEEE-754 `-0.0`, subnormal, `Inf`, or `NaN` semantics.
  - **Safe usage**: expose `copex` via target intrinsics (`__builtin_pi32v2_copex`) and fast-math DSP libraries (matching JieLi's `math_fast_function`), marking `r_hi` as clobbered on `m=22..26` and respecting swapped operand order on `m=12/28` (`hi - lo`) and `m=10/26` (`hi / lo`).

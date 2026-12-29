#!/usr/bin/env python3
"""Tests for the DXBC -> GLSL ES translator.

Builds DXBC containers (see mkdxbc.py) and checks what the translator makes of
them. Run under ASan/UBSan: shader bytecode arrives inside a downloaded map, so
the corruption pass matters as much as the happy path.

  python3 tools/dxbc/run_tests.py [path-to-dxbctool-binary]
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mkdxbc as m  # noqa: E402

BINARY = sys.argv[1] if len(sys.argv) > 1 else "/tmp/dxbctool"

passed = 0
failed = 0
tmpdir = tempfile.mkdtemp(prefix="dxbc-")

# Opcodes used by the fixtures, by their D3D10_SB_OPCODE_TYPE numbers.
ADD, AND, BREAK, DISCARD, DIV, DP3, ELSE, ENDIF, ENDLOOP = 0, 1, 2, 13, 14, 16, 18, 21, 22
EQ, EXP, FRC, FTOI, GE, IADD, IF, IMAD, ISHL, ITOF = 24, 25, 26, 27, 29, 30, 31, 35, 41, 43
LD, LOG, LOOP, LT, MAD, MIN, MAX, MOV, MOVC, MUL = 45, 47, 48, 49, 50, 51, 52, 54, 55, 56
NE, RET, RSQ, SAMPLE, SAMPLE_L, SQRT, SINCOS, UTOF = 57, 62, 68, 69, 72, 75, 77, 86
DCL_RESOURCE, DCL_CONSTANT_BUFFER, DCL_SAMPLER = 88, 89, 90
DCL_INPUT, DCL_INPUT_PS, DCL_OUTPUT, DCL_OUTPUT_SIV = 95, 98, 101, 103
DCL_TEMPS, DCL_INDEXABLE_TEMP, DCL_GLOBAL_FLAGS = 104, 105, 106
GATHER4, RCP, RESINFO, SWAPC = 109, 129, 61, 142

X, Y, Z, W = 0, 1, 2, 3
TEMP, INPUT, OUTPUT, RESOURCE, SAMPLER_T = (
    m.OPERAND_TEMP, m.OPERAND_INPUT, m.OPERAND_OUTPUT, m.OPERAND_RESOURCE, m.OPERAND_SAMPLER)


def check(name, condition, detail=""):
    global passed, failed
    if condition:
        passed += 1
    else:
        failed += 1
        print("FAIL  %s%s" % (name, ("  -- " + detail) if detail else ""))


GLSLANG = shutil.which("glslangValidator")
glslang_enabled = True  # switched off for the corruption passes, which feed it garbage on purpose
glslang_checked = 0
glslang_failures = []


def _glslang_stage(source):
    """Which stage a translated program is, from what it declares."""
    if "local_size_x" in source:
        return "comp"
    if "max_vertices" in source or re.search(r"layout\((points|lines|triangles)[^)]*\) in;", source):
        return "geom"
    if "gl_Position" in source or " in_" in source or "num_views" in source:
        return "vert"
    return "frag"


def glslang_compile(source, label):
    """Compiles a translated program with the Khronos reference front-end, when
    it is installed. The string checks below say the translator emitted what was
    intended; this says a GLSL ES compiler accepts it."""
    global glslang_checked
    if GLSLANG is None or not glslang_enabled or not source.startswith("#version"):
        return
    path = os.path.join(tmpdir, "check." + _glslang_stage(source))
    with open(path, "w") as handle:
        handle.write(source)
    proc = subprocess.run([GLSLANG, path], capture_output=True, text=True, errors="replace", timeout=60)
    glslang_checked += 1
    if proc.returncode != 0:
        glslang_failures.append((label, (proc.stdout + proc.stderr).strip()[:600], source))


def run(mode, data, name="case.dxbc"):
    path = os.path.join(tmpdir, name)
    with open(path, "wb") as handle:
        handle.write(data)
    proc = subprocess.run([BINARY, mode, path], capture_output=True, timeout=60)
    text = proc.stdout.decode("utf-8", errors="replace")
    head, _, source = text.partition("---\n")
    fields = {}
    lists = {}
    for line in head.splitlines():
        key, _, value = line.partition("=")
        lists.setdefault(key, []).append(value)
        fields.setdefault(key, value)
    if mode.startswith("glsl") and fields.get("ok") == "1" and not os.environ.get("VIVIFY_SKIP_GLSLANG"):
        glslang_compile(source, "%s case #%d" % (mode, passed + failed))
    return proc, fields, lists, source


# ---------------------------------------------------------------------------
# Fixtures
# ---------------------------------------------------------------------------

def globals_cbuffer(variables, size):
    return m.rdef_chunk(
        constant_buffers=[{"name": "$Globals", "size": size, "variables": variables}],
        bindings=[{"name": "$Globals", "type": 0, "dimension": 0, "bind_point": 0}])


def rdef_with_texture(variables, size, textures):
    bindings = [{"name": "$Globals", "type": 0, "dimension": 0, "bind_point": 0}]
    for index, (name, dimension) in enumerate(textures):
        bindings.append({"name": name, "type": 2, "dimension": dimension, "bind_point": index})
    return m.rdef_chunk(
        constant_buffers=[{"name": "$Globals", "size": size, "variables": variables}],
        bindings=bindings)


VECTOR4 = {"class": 1, "type": 3, "rows": 1, "columns": 4}
MATRIX4 = {"class": 3, "type": 3, "rows": 4, "columns": 4}
SCALAR = {"class": 0, "type": 3, "rows": 1, "columns": 1}
SCALAR_INT = {"class": 0, "type": 2, "rows": 1, "columns": 1}


def variable(name, offset, size, shape, elements=0):
    entry = dict(shape)
    entry.update({"name": name, "offset": offset, "size": size, "elements": elements})
    return entry


def simple_vertex():
    isgn = m.signature_chunk([
        {"name": "POSITION", "index": 0, "register": 0},
        {"name": "TEXCOORD", "index": 0, "register": 1, "mask": 0x3, "rw_mask": 0x3},
    ], b"ISGN")
    osgn = m.signature_chunk([
        {"name": "SV_POSITION", "index": 0, "register": 0, "sv": 1, "rw_mask": 0},
        {"name": "TEXCOORD", "index": 0, "register": 1, "mask": 0x3, "rw_mask": 0xC},
    ], b"OSGN")
    rdef = globals_cbuffer([
        variable("unity_MatrixVP", 0, 64, MATRIX4),
        variable("_MainTex_ST", 64, 16, VECTOR4),
    ], 80)
    code = []
    code += m.insn(DCL_GLOBAL_FLAGS, controls=1)
    code += m.insn(DCL_CONSTANT_BUFFER, m.src_cb(0, 5))
    code += m.insn(DCL_INPUT, m.dest(INPUT, 0))
    code += m.insn(DCL_INPUT, m.dest(INPUT, 1, 0x3))
    code += m.insn(DCL_OUTPUT_SIV, m.dest(OUTPUT, 0), extra=[1])
    code += m.insn(DCL_OUTPUT, m.dest(OUTPUT, 1, 0x3))
    code += m.insn(DCL_TEMPS, extra=[1])
    code += m.insn(MUL, m.dest(TEMP, 0), m.src(INPUT, 0, (X, X, X, X)), m.src_cb(0, 0))
    code += m.insn(MAD, m.dest(TEMP, 0), m.src(INPUT, 0, (Y, Y, Y, Y)), m.src_cb(0, 1),
                   m.src(TEMP, 0))
    code += m.insn(MAD, m.dest(TEMP, 0), m.src(INPUT, 0, (Z, Z, Z, Z)), m.src_cb(0, 2),
                   m.src(TEMP, 0))
    code += m.insn(ADD, m.dest(OUTPUT, 0), m.src(TEMP, 0), m.src_cb(0, 3))
    code += m.insn(MAD, m.dest(OUTPUT, 1, 0x3), m.src(INPUT, 1, (X, Y, X, X)),
                   m.src_cb(0, 4, (X, Y, X, X)), m.src_cb(0, 4, (Z, W, Z, Z)))
    code += m.insn(RET)
    return m.container([rdef, isgn, osgn, m.shex_chunk([code], stage=1)])


def pixel_shader(body, variables=(variable("_Color", 0, 16, VECTOR4),), size=16,
                 textures=(("_MainTex", 4),), inputs=None, outputs=None, temps=1):
    isgn = m.signature_chunk(inputs if inputs is not None else [
        {"name": "TEXCOORD", "index": 0, "register": 0, "mask": 0x3, "rw_mask": 0x3},
    ], b"ISGN")
    osgn = m.signature_chunk(outputs if outputs is not None else [
        {"name": "SV_Target", "index": 0, "register": 0, "rw_mask": 0},
    ], b"OSGN")
    rdef = rdef_with_texture(list(variables), size, list(textures))
    code = []
    code += m.insn(DCL_GLOBAL_FLAGS, controls=1)
    code += m.insn(DCL_CONSTANT_BUFFER, m.src_cb(0, (size + 15) // 16))
    for index, _ in enumerate(textures):
        code += m.insn(DCL_SAMPLER, m.dest(SAMPLER_T, index))
        code += m.insn(DCL_RESOURCE, m.dest(RESOURCE, index), extra=[0x5555])
    code += m.insn(DCL_INPUT_PS, m.dest(INPUT, 0, 0x3), controls=(2 << 0))
    code += m.insn(DCL_OUTPUT, m.dest(OUTPUT, 0))
    if temps:
        code += m.insn(DCL_TEMPS, extra=[temps])
    code += body
    code += m.insn(RET)
    return m.container([rdef, isgn, osgn, m.shex_chunk([code], stage=0)])


# ---------------------------------------------------------------------------
# Container and reflection
# ---------------------------------------------------------------------------

vertex = simple_vertex()
proc, fields, lists, _ = run("parse", vertex)
check("vertex parses", fields.get("ok") == "1", fields.get("error", ""))
check("vertex stage", fields.get("stage") == "vertex", fields.get("stage", ""))
check("vertex version", fields.get("version") == "5.0", fields.get("version", ""))
check("vertex temps", fields.get("temps") == "1", fields.get("temps", ""))
check("vertex creator", fields.get("creator") == "vivify-quest test", fields.get("creator", ""))
check("vertex inputs", len(lists.get("input", [])) == 2, str(lists.get("input")))
check("vertex outputs", len(lists.get("output", [])) == 2, str(lists.get("output")))
check("vertex cbuffer", fields.get("cbuffer", "").startswith("$Globals size=80 bind=0"),
      fields.get("cbuffer", ""))
check("vertex cbvars", len(lists.get("cbvar", [])) == 2, str(lists.get("cbvar")))
check("matrix reflected", "unity_MatrixVP offset=0 size=64 class=3" in lists.get("cbvar", [""])[0],
      str(lists.get("cbvar")))

proc, fields, _, _ = run("disasm", vertex)
disassembly = proc.stdout.decode("utf-8", errors="replace")
expected = """ok=1
vertex_5_0
dcl_globalFlags
dcl_constantbuffer cb0[5]
dcl_input v[0]
dcl_input v[1].xy
dcl_output_siv o[0]
dcl_output o[1].xy
dcl_temps 1
mul r[0], v[0].xxxx, cb0[0]
mad r[0], v[0].yyyy, cb0[1], r[0]
mad r[0], v[0].zzzz, cb0[2], r[0]
add o[0], r[0], cb0[3]
mad o[1].xy, v[1].xyxx, cb0[4].xyxx, cb0[4].zwzz
ret
"""
check("vertex disassembly", disassembly == expected, repr(disassembly))

proc, fields, lists, source = run("glsl", vertex)
check("vertex translates", fields.get("ok") == "1", fields.get("error", ""))
check("vertex version line", source.startswith("#version 300 es\n"), source[:40])
check("attribute naming", "in vec4 in_POSITION0;" in source, source)
check("varying naming", "out vec4 vs_TEXCOORD0;" in source, source)
check("matrix uniform naming", "uniform vec4 hlslcc_mtx4x4unity_MatrixVP[4];" in source, source)
check("clip position", "gl_Position.xyzw = (intBitsToFloat(r0.xyzw) + hlslcc_mtx4x4unity_MatrixVP[3].xyzw);" in source,
      source)
check("swizzle collapse", "_MainTex_ST.xy + _MainTex_ST.zw" in source, source)
check("temp declared", "vec4 r0;" in source, source)
check("uniforms listed", lists.get("uniform") == ["hlslcc_mtx4x4unity_MatrixVP", "_MainTex_ST"],
      str(lists.get("uniform")))
check("no samplers listed", "sampler" not in lists, str(lists.get("sampler")))

# ---------------------------------------------------------------------------
# Fragment shaders
# ---------------------------------------------------------------------------

body = []
body += m.insn(SAMPLE, m.dest(TEMP, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0))
body += m.insn(MUL, m.dest(OUTPUT, 0), m.src(TEMP, 0), m.src_cb(0, 0), saturate=True)
proc, fields, lists, source = run("glsl", pixel_shader(body))
check("texture translates", fields.get("ok") == "1", fields.get("error", ""))
check("sampler declared", "uniform highp sampler2D _MainTex;" in source, source)
check("texture call", "texture(_MainTex, vs_TEXCOORD0.xy).xyzw" in source, source)
check("saturate wraps", "clamp((intBitsToFloat(r0.xyzw) * _Color.xyzw), 0.0, 1.0)" in source, source)
check("fragment output", "layout(location = 0) out vec4 SV_Target0;" in source, source)
check("samplers listed", lists.get("sampler") == ["_MainTex"], str(lists.get("sampler")))

# A depth-only pixel program (Through The Screen's AreaLit/LightMeshClear):
# SV_Depth's signature entry has no register (0xFFFFFFFF) and, in that
# bundle, no system-value type either. It was declared as a colour output at
# layout(location = 4294967295), which no GLSL ES compiler accepts, so every
# variant of the shader stayed undrawable.
OPERAND_OUTPUT_DEPTH = 12
body = m.insn(MOV, m.dest(OPERAND_OUTPUT_DEPTH, None, 0x1), m.imm_float(1.0))
depth_only = pixel_shader(body, temps=0, outputs=[
    {"name": "SV_Depth", "index": 0, "register": 0xFFFFFFFF, "sv": 0, "mask": 0x1, "rw_mask": 0xE},
])
proc, fields, _, source = run("glsl", depth_only)
check("depth-only pixel program translates", fields.get("ok") == "1", fields.get("error", "") + source)
check("depth is written through gl_FragDepth", "gl_FragDepth" in source, source)
check("depth is not declared as a colour output", "SV_Depth0" not in source and "4294967295" not in source, source)

# A masked write must only evaluate the components it writes.
body = m.insn(MUL, m.dest(OUTPUT, 0, 0x6), m.src(INPUT, 0, (Y, Z, W, X)), m.src_cb(0, 0))
proc, fields, _, source = run("glsl", pixel_shader(body, temps=0))
check("masked write", "SV_Target0.yz = (vs_TEXCOORD0.zw * _Color.yz);" in source, source)

# Comparisons produce D3D's all-bits-set, not a GLSL bool.
body = m.insn(LT, m.dest(TEMP, 0, 0x3), m.src(INPUT, 0), m.src_cb(0, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("vector compare", "r0.xy = -ivec2(lessThan(vs_TEXCOORD0.xy, _Color.xy));" in source,
      source)

body = m.insn(GE, m.dest(TEMP, 0, 0x1), m.src(INPUT, 0), m.src_cb(0, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("scalar compare", "r0.x = (vs_TEXCOORD0.x >= _Color.x) ? -1 : 0;" in source, source)

# movc selects per component off an integer-typed condition.
body = m.insn(MOVC, m.dest(OUTPUT, 0, 0x3), m.src(TEMP, 0), m.src_cb(0, 0), m.src(INPUT, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("vector movc",
      "mix(vs_TEXCOORD0.xy, _Color.xy, notEqual(r0.xy, ivec2(0)))" in source, source)
body = m.insn(MOVC, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0), m.src_cb(0, 0), m.src(INPUT, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("scalar movc", "((r0.x != 0) ? _Color.x : vs_TEXCOORD0.x)" in source, source)

# Integer maths round-trips through the bit-cast form.
body = m.insn(IADD, m.dest(TEMP, 0, 0x1), m.src(TEMP, 0), m.imm_int(3) if False else m.imm_int(3))
body += m.insn(ITOF, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("integer add", "r0.x = r0.x + 3;" in source, source)
check("int to float", "SV_Target0.x = float(r0.x);" in source, source)

# Source modifiers.
body = m.insn(ADD, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0, modifier=m.MOD_NEG),
              m.src_cb(0, 0, modifier=m.MOD_ABS))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("negate modifier", "(-intBitsToFloat(r0.x))" in source, source)
check("absolute modifier", "abs(_Color.x)" in source, source)

# Control flow.
body = m.insn(IF, m.src(TEMP, 0), controls=(1 << 7))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src_cb(0, 0))
body += m.insn(ELSE)
body += m.insn(DISCARD, m.src(TEMP, 0), controls=(1 << 7))
body += m.insn(ENDIF)
proc, fields, _, source = run("glsl", pixel_shader(body))
check("if emitted", "if (r0.x != 0) {" in source, source)
check("else emitted", "} else {" in source, source)
check("discard emitted", "if (r0.x != 0) discard;" in source, source)

# Integers never pass through a float variable (0.14.22). GLSL ES lets a GPU
# flush denormals to zero and Adreno does; as float bits the integers 1, 2, 3
# are denormals, so 743 Aether's voronoi loop counter (for i = -1..1) never got
# past zero, and the first frame to draw it hung the GPU. And -1, DXBC's
# "true", is a NaN as a float literal: it used to be written 0.0.
BREAKC, ILT = 3, 34
body = m.insn(MOV, m.dest(TEMP, 0, 0x1), m.imm_int(-1))
body += m.insn(LOOP)
body += m.insn(ILT, m.dest(TEMP, 0, 0x2), m.imm_int(1), m.src(TEMP, 0, (X, X, X, X)))
body += m.insn(BREAKC, m.src(TEMP, 0, (Y, Y, Y, Y)), controls=(1 << 7))
body += m.insn(IADD, m.dest(TEMP, 0, 0x1), m.src(TEMP, 0, (X, X, X, X)), m.imm_int(1))
body += m.insn(ENDLOOP)
body += m.insn(ITOF, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("integer loop translates", fields.get("ok") == "1", fields.get("error", ""))
check("temps are integer bit registers", "ivec4 r0;" in source and "vec4 r0;" not in source.replace("ivec4 r0;", ""),
      source)
check("a -1 literal is copied as the integer -1", "r0.x = -1;" in source, source)
check("counted loop emits a for loop",
      "for (int vivify_loop0 = -1; vivify_loop0 <= 1; vivify_loop0++)" in source and
      "r0.x = vivify_loop0;" in source and
      "r0.y = (1 < r0.x) ? -1 : 0;" in source and
      "r0.x = 2;" in source and
      "r0.y = -1;" in source, source)
check("no integer round-trips through a float", "intBitsToFloat(floatBitsToInt(" not in source and
      "floatBitsToInt(intBitsToFloat(" not in source, source)

body = m.insn(MOV, m.dest(TEMP, 0, 0x3), m.imm_int(1, -1))
body += m.insn(MOV, m.dest(OUTPUT, 0, 0x1), m.imm_int(-1))
body += m.insn(MOV, m.dest(OUTPUT, 0, 0x2), m.imm_float(0.5))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("integer literals copy exactly into temps", "r0.xy = ivec2(1, -1);" in source, source)
check("a -1 literal written to a float output keeps its bits", "SV_Target0.x = intBitsToFloat(-1);" in source,
      source)
check("a float literal into an output stays a float", "SV_Target0.y = intBitsToFloat(1056964608);" in source or
      "SV_Target0.y = 0.5;" in source, source)

body = m.insn(MOVC, m.dest(TEMP, 0, 0x3), m.src(TEMP, 0, (Z, W, Z, W)), m.imm_int(1, 2), m.src(TEMP, 0, (X, Y, X, Y)))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("a vector movc into a temp selects bits", "ivec2 sel_movc" in source and
      "(sel_movc" in source and "mix(" not in source, source)

body = m.insn(LOOP)
body += m.insn(ADD, m.dest(TEMP, 0), m.src(TEMP, 0), m.imm_float(1.0))
body += m.insn(BREAK)
body += m.insn(ENDLOOP)
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("loop emitted", "while (true) {" in source, source)
check("break emitted", "break;" in source, source)
check("float literal", "vec4(1, 1, 1, 1)" in source or "1.0" in source, source)

# rcp, sincos and the two-destination shape.
body = m.insn(RCP, m.dest(TEMP, 0, 0x3), m.src(INPUT, 0))
body += m.insn(SINCOS, m.dest(TEMP, 0, 0x1), m.src_null(), m.src(INPUT, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("reciprocal", "(vec2(1.0) / vs_TEXCOORD0.xy)" in source, source)
check("sincos sin only", "sin(vs_TEXCOORD0.x)" in source and "cos(" not in source, source)

# Scalar cbuffer variables get their own uniform, and packing is respected.
variables = (variable("_Color", 0, 16, VECTOR4), variable("_Cutoff", 16, 4, SCALAR),
             variable("_Fade", 20, 4, SCALAR))
body = m.insn(ADD, m.dest(OUTPUT, 0, 0x1), m.src_cb(0, 1, (X, X, X, X)),
              m.src_cb(0, 1, (Y, Y, Y, Y)))
proc, fields, lists, source = run("glsl", pixel_shader(body, variables=variables, size=32, temps=0))
check("scalar uniforms", "uniform float _Cutoff;" in source and "uniform float _Fade;" in source,
      source)
check("scalar packing", "(_Cutoff + _Fade)" in source, source)

# An integer-typed cbuffer variable is read as bits, not converted.
variables = (variable("_Mode", 0, 4, SCALAR_INT),)
body = m.insn(ITOF, m.dest(OUTPUT, 0, 0x1), m.src_cb(0, 0, (X, X, X, X)))
proc, fields, _, source = run("glsl", pixel_shader(body, variables=variables, size=16, temps=0))
check("int uniform declared", "uniform int _Mode;" in source, source)
check("int uniform read as bits", "float(_Mode)" in source, source)

# Array variables and dynamic indexing.
variables = (variable("_Points", 0, 128, VECTOR4, elements=8),)
dynamic = m._operand(m.OPERAND_CONSTANT_BUFFER, [0, 2], swizzle=(X, Y, Z, W))
# Rebuild the row index as relative: index representation 3 (immediate + relative).
token = dynamic[0] & ~(0x7 << 25)
token |= 3 << 25
dynamic = [token, 0, 2] + m.src(TEMP, 0, (X, X, X, X))
body = m.insn(MOV, m.dest(OUTPUT, 0), dynamic)
proc, fields, _, source = run("glsl", pixel_shader(body, variables=variables, size=128))
check("array uniform", "uniform vec4 _Points[8];" in source, source)
check("dynamic index", "_Points[r0.x + 2].xyzw" in source, source)

# The same dynamic index against a non-array variable has no named form.
variables = (variable("_Color", 0, 16, VECTOR4), variable("_Tint", 16, 16, VECTOR4),
             variable("_Rim", 32, 16, VECTOR4))
proc, fields, _, source = run("glsl", pixel_shader(body, variables=variables, size=48))
check("dynamic index refused", fields.get("ok") == "0", source)
check("dynamic index reason", "not an array" in fields.get("error", ""), fields.get("error", ""))

# Immediate constant buffers.
body = m.immediate_constant_buffer([(1.0, 2.0, 3.0, 4.0), (5.0, 6.0, 7.0, 8.0)])
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src_icb(1))
proc, fields, _, source = run("glsl", pixel_shader(body, temps=0))
check("immediate cbuffer", "const vec4 ImmCB[2] = vec4[2](" in source, source)
check("immediate cbuffer read", "ImmCB[1].xyzw" in source, source)

# Texture dimensions.
body = m.insn(SAMPLE, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0))
proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_Cube", 9),), temps=0))
check("cube sampler", "uniform highp samplerCube _Cube;" in source, source)
check("cube coordinates", "texture(_Cube, vs_TEXCOORD0.xyz)" in source, source)

proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_Volume", 8),), temps=0))
check("3d sampler", "uniform highp sampler3D _Volume;" in source, source)

# A buffer texture has no sampler state and no mip chain: GLSL ES can only
# fetch it by texel, so a filtered fetch from one is refused rather than
# emitted as a texture() call that would not compile.
proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_Buffer", 1),), temps=0))
check("filtered fetch from a buffer texture refused", fields.get("ok") == "0", source)
check("filtered fetch reason names the texture", "_Buffer" in fields.get("error", ""),
      fields.get("error", ""))

proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_MS", 6),), temps=0))
check("filtered fetch from a multisample texture refused", fields.get("ok") == "0", source)

# sample_l carries its lod through.
body = m.insn(SAMPLE_L, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0),
              m.src(SAMPLER_T, 0), m.imm_float(2.0))
proc, fields, _, source = run("glsl", pixel_shader(body, temps=0))
check("sample_l", "textureLod(_MainTex, vs_TEXCOORD0.xy, 2.0)" in source, source)

# The resource operand's swizzle decides which channel lands where.
body = m.insn(SAMPLE, m.dest(OUTPUT, 0, 0x1), m.src(INPUT, 0),
              m.src(RESOURCE, 0, (W, W, W, W)), m.src(SAMPLER_T, 0))
proc, fields, _, source = run("glsl", pixel_shader(body, temps=0))
check("resource swizzle", "texture(_MainTex, vs_TEXCOORD0.xy).w" in source, source)

# ---------------------------------------------------------------------------
# Refusals
# ---------------------------------------------------------------------------

MSAD = 213
body = m.insn(MSAD, m.dest(TEMP, 0), m.src(TEMP, 0), m.src(TEMP, 0), m.src(TEMP, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, _ = run("glsl", pixel_shader(body))
check("unsupported opcode refused", fields.get("ok") == "0", fields.get("error", ""))
check("unsupported opcode named", "msad" in fields.get("error", ""), fields.get("error", ""))

DADD = 191
body = m.insn(DADD, m.dest(TEMP, 0), m.src(TEMP, 0), m.src(TEMP, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, _ = run("glsl", pixel_shader(body))
check("double precision refused", fields.get("ok") == "0", fields.get("error", ""))
check("double precision reason", "double" in fields.get("error", ""), fields.get("error", ""))

# Tessellation is the one stage left untranslated, and on purpose: a hull
# program is several instruction streams with their own register spaces, and
# getting it wrong is worse than not doing it.
hull = m.container([m.shex_chunk([m.insn(RET)], stage=3)])
proc, fields, _, _ = run("glsl", hull)
check("hull refused", fields.get("ok") == "0", fields.get("error", ""))
check("hull reason", "tessellation" in fields.get("error", ""), fields.get("error", ""))

sm3 = m.container([m.shex_chunk([m.insn(RET)], stage=1, major=3)])
proc, fields, _, _ = run("glsl", sm3)
check("shader model 3 refused", fields.get("ok") == "0", fields.get("error", ""))

# A cb read with no reflection data behind it must not invent a uniform.
noreflect = m.container([
    m.signature_chunk([{"name": "TEXCOORD", "index": 0, "register": 0}], b"ISGN"),
    m.signature_chunk([{"name": "SV_Target", "index": 0, "register": 0, "rw_mask": 0}], b"OSGN"),
    m.shex_chunk([m.insn(MOV, m.dest(OUTPUT, 0), m.src_cb(0, 0)) + m.insn(RET)], stage=0),
])
proc, fields, _, _ = run("glsl", noreflect)
check("undeclared cbuffer refused", fields.get("ok") == "0", fields.get("error", ""))
check("undeclared cbuffer reason", "b0" in fields.get("error", ""), fields.get("error", ""))

# ---------------------------------------------------------------------------
# Everything the first version of this translator refused
# ---------------------------------------------------------------------------

DCL_SAMPLER_C = 90
SAMPLE_C, SAMPLE_C_LZ, GATHER4, LD_MS, RESINFO_OP = 70, 71, 109, 46, 61
BFI, UBFE, IBFE, BFREV, COUNTBITS = 140, 138, 139, 141, 134
FIRSTBIT_HI, FIRSTBIT_LO, F32TOF16, F16TOF32 = 135, 136, 130, 131
UADDC, SWAPC_OP, IMUL_OP, LABEL_OP, CALL_OP = 132, 142, 38, 44, 4
DCL_THREAD_GROUP, DCL_UAV_RAW, STORE_RAW, LD_RAW = 155, 157, 166, 165
DCL_TGSM_RAW, SYNC, IMM_ATOMIC_IADD = 159, 190, 180
EMIT, CUT, DCL_GS_INPUT_PRIMITIVE, DCL_GS_OUTPUT_TOPOLOGY, DCL_MAXOUT = 19, 9, 93, 92, 94

# A compile-time texel offset changes which texel is read. The first version of
# this decoder parsed the extended token and threw it away, which is a silent
# wrong answer -- the worst kind. It now becomes GLSL's offset argument.
body = m.insn(SAMPLE, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0),
              m.src(SAMPLER_T, 0))
offset_token = 1 | ((1 & 0xF) << 9) | ((-2 & 0xF) << 13)
body = [body[0] | 0x80000000] + [offset_token] + body[1:]
body[0] = (body[0] & ~(0x7F << 24)) | ((len(body)) << 24)
proc, fields, _, source = run("glsl", pixel_shader(body, temps=0))
check("sample offset survives", "textureOffset(_MainTex, vs_TEXCOORD0.xy, ivec2(1, -2))" in source,
      source + fields.get("error", ""))

# Offset overloads do not all use the same argument order. Bias follows the
# offset, while explicit LOD precedes it. Shadow gathers put refZ before it.
def texture_offset_instruction(opcode, *operands):
    instruction = m.insn(opcode, *operands)
    instruction = [instruction[0] | 0x80000000, offset_token] + instruction[1:]
    instruction[0] = (instruction[0] & ~(0x7F << 24)) | (len(instruction) << 24)
    return instruction


for dimension, coordinates, offset in ((4, "xy", "ivec2(1, -2)"),
                                       (5, "xyz", "ivec2(1, -2)"),
                                       (8, "xyz", "ivec3(1, -2, 0)")):
    for opcode, function, tail in ((74, "textureOffset", offset + ", 2.0"),
                                    (SAMPLE_L, "textureLodOffset", "2.0, " + offset)):
        body = texture_offset_instruction(opcode, m.dest(OUTPUT, 0), m.src(INPUT, 0),
            m.src(RESOURCE, 0), m.src(SAMPLER_T, 0), m.imm_float(2.0))
        proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_MainTex", dimension),), temps=0))
        expected = f"{function}(_MainTex, vs_TEXCOORD0.{coordinates}, {tail})"
        check(f"offset argument order opcode {opcode} shape {dimension}", fields.get("ok") == "1" and expected in source,
              source + fields.get("error", ""))

for dimension, coordinates in ((4, "xy"), (5, "xyz")):
    for comparison in (False, True):
        operands = [m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0)]
        if comparison:
            operands.append(m.imm_float(0.5))
        body = texture_offset_instruction(126 if comparison else GATHER4, *operands)
        proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_Tex", dimension),), temps=0))
        tail = "0.5, ivec2(1, -2)" if comparison else "ivec2(1, -2), 0"
        expected = f"textureGatherOffset(_Tex, vs_TEXCOORD0.{coordinates}, {tail})"
        check(f"gather offset argument order comparison {comparison} shape {dimension}",
              fields.get("ok") == "1" and expected in source, source + fields.get("error", ""))

# nointerpolation on an input is not cosmetic: an integer varying interpolated
# linearly arrives as garbage, which is why D3D marks those constant.
body = m.insn(MOV, m.dest(OUTPUT, 0), m.src(INPUT, 0))
flat_shader = pixel_shader(body, temps=0)
proc, fields, _, source = run("glsl", flat_shader)
check("smooth varying has no qualifier", "\nin vec4 vs_TEXCOORD0;" in source, source)


def pixel_with_dcl_ps_mode(mode):
    """Rebuilds the fragment fixture with a chosen interpolation mode."""
    isgn = m.signature_chunk([
        {"name": "TEXCOORD", "index": 0, "register": 0, "mask": 0x3, "rw_mask": 0x3}], b"ISGN")
    osgn = m.signature_chunk([
        {"name": "SV_Target", "index": 0, "register": 0, "rw_mask": 0}], b"OSGN")
    rdef = globals_cbuffer([variable("_Color", 0, 16, VECTOR4)], 16)
    code = m.insn(DCL_INPUT_PS, m.dest(INPUT, 0, 0x3), controls=mode)
    code += m.insn(DCL_OUTPUT, m.dest(OUTPUT, 0))
    code += m.insn(MOV, m.dest(OUTPUT, 0), m.src(INPUT, 0))
    code += m.insn(RET)
    return m.container([rdef, isgn, osgn, m.shex_chunk([code], stage=0)])


proc, fields, _, source = run("glsl", pixel_with_dcl_ps_mode(1))
check("nointerpolation becomes flat", "flat in vec4 vs_TEXCOORD0;" in source, source)
proc, fields, _, source = run("glsl", pixel_with_dcl_ps_mode(3))
check("centroid survives", "centroid in vec4 vs_TEXCOORD0;" in source, source)

# Depth comparison needs a shadow sampler, and the comparison value folds into
# the coordinate.
body = m.insn(SAMPLE_C_LZ, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0),
              m.src(SAMPLER_T, 0), m.src_cb(0, 0, (X, X, X, X)))
proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_ShadowMap", 4),), temps=0))
check("shadow sampler declared", "uniform highp sampler2DShadow _ShadowMap;" in source,
      source + fields.get("error", ""))
check("comparison folds into the coordinate",
      "textureLod(_ShadowMap, vec3(vs_TEXCOORD0.xy, _Color.x), 0.0)" in source, source)

# A level-zero comparison cannot become an implicit derivative-based sample.
# Validate both the 2D explicit-LOD and array/cube zero-gradient core overloads.
for dimension, coordinates, tail in ((4, "xy", "0.0"),
                                      (5, "xyz", "vec2(0.0), vec2(0.0)"),
                                      (9, "xyz", "vec3(0.0), vec3(0.0)")):
    for offset in (False, True):
        if dimension == 9 and offset:
            continue  # Cube offsets have no core overload.
        for implicit in (False, True):
            opcode = SAMPLE_C if implicit else SAMPLE_C_LZ
            operands = (m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0),
                        m.src(SAMPLER_T, 0), m.imm_float(0.5))
            body = texture_offset_instruction(opcode, *operands) if offset else m.insn(opcode, *operands)
            proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_Shadow", dimension),), temps=0))
            function = "texture" if implicit else ("textureLod" if dimension == 4 else "textureGrad")
            implicit_array_offset = implicit and dimension == 5 and offset
            if implicit_array_offset: function = "textureGrad"
            if offset: function += "Offset"
            vector = "vec3" if dimension == 4 else "vec4"
            expected = f"{function}(_Shadow, {vector}(vs_TEXCOORD0.{coordinates}, 0.5)"
            if not implicit: expected += ", " + tail
            elif implicit_array_offset: expected += ", dFdx(vs_TEXCOORD0.xy), dFdy(vs_TEXCOORD0.xy)"
            if offset: expected += ", ivec2(1, -2)"
            expected += ")"
            check(f"shadow sample keeps LOD mode shape {dimension} offset {offset} implicit {implicit}",
                  fields.get("ok") == "1" and expected in source, source + fields.get("error", ""))


def comparison_vertex(body, dimension):
    isgn = m.signature_chunk([{"name": "TEXCOORD", "index": 0, "register": 0}], b"ISGN")
    osgn = m.signature_chunk([{"name": "SV_POSITION", "index": 0, "register": 0, "sv": 1}], b"OSGN")
    rdef = rdef_with_texture([], 16, [("_Shadow", dimension)])
    code = m.insn(DCL_GLOBAL_FLAGS, controls=1)
    code += m.insn(DCL_INPUT, m.dest(INPUT, 0))
    code += m.insn(DCL_OUTPUT_SIV, m.dest(OUTPUT, 0), extra=[1])
    code += m.insn(DCL_RESOURCE, m.dest(RESOURCE, 0), extra=[0x5555])
    code += m.insn(DCL_SAMPLER, m.dest(SAMPLER_T, 0))
    return m.container([rdef, isgn, osgn, m.shex_chunk([code + body + m.insn(RET)], stage=1)])


for dimension, offset, implicit in ((4, False, False), (4, True, False),
                                     (5, False, False), (5, True, False),
                                     (9, False, False), (5, True, True)):
    opcode = SAMPLE_C if implicit else SAMPLE_C_LZ
    operands = (m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0), m.imm_float(0.5))
    body = texture_offset_instruction(opcode, *operands) if offset else m.insn(opcode, *operands)
    proc, fields, _, source = run("glsl", comparison_vertex(body, dimension))
    expected = "textureLod" if dimension == 4 else "textureGrad"
    if offset: expected += "Offset"
    check(f"nonfragment shadow base sampling shape {dimension} offset {offset} implicit {implicit}",
          fields.get("ok") == "1" and expected + "(_Shadow" in source and "dFdx(" not in source and "dFdy(" not in source,
          source + fields.get("error", ""))

# Keep malformed comparisons out of GLSL rather than using the sampler as refZ.
for opcode in (SAMPLE_C, SAMPLE_C_LZ, 126):
    body = m.insn(opcode, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0))
    proc, fields, _, source = run("glsl", pixel_shader(body, textures=(("_Shadow", 4),), temps=0))
    check(f"comparison opcode {opcode} requires refZ", fields.get("ok") == "0", source)

# gather4 is GLSL ES 3.10, so the version escalates on its own.
body = m.insn(GATHER4, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0, (Y, Y, Y, Y)),
              m.src(SAMPLER_T, 0))
proc, fields, _, source = run("glsl", pixel_shader(body, temps=0))
check("gather4 translates", fields.get("ok") == "1", fields.get("error", ""))
check("gather4 escalates the version", source.startswith("#version 310 es"), source[:20])
check("gather4 picks its channel", "textureGather(_MainTex, vs_TEXCOORD0.xy, 1)" in source, source)

# Bit manipulation.
body = m.insn(COUNTBITS, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("countbits", "uintBitsToFloat(uint(bitCount(uint(r0.x))))" in source,
      source + fields.get("error", ""))

body = m.insn(BFREV, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("bfrev", "bitfieldReverse(uint(r0.x))" in source, source)

body = m.insn(FIRSTBIT_HI, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("firstbit_hi counts from the high end", "(31 - findMSB(" in source, source)

body = m.insn(FIRSTBIT_LO, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("firstbit_lo is findLSB", "findLSB(" in source, source)

body = m.insn(UBFE, m.dest(OUTPUT, 0, 0x1), m.imm_int(8), m.imm_int(4), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("ubfe masks its width and offset to five bits",
      "bitfieldExtract(uint(r0.x), (4) & 31, (8) & 31)" in source,
      source + fields.get("error", ""))

body = m.insn(BFI, m.dest(OUTPUT, 0, 0x1), m.imm_int(8), m.imm_int(4), m.src(TEMP, 0),
              m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("bfi", "bitfieldInsert(" in source, source + fields.get("error", ""))

body = m.insn(F32TOF16, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("f32tof16 keeps only the low half", "packHalf2x16(vec2(intBitsToFloat(r0.x), 0.0)) & 0xffffu" in source,
      source + fields.get("error", ""))

body = m.insn(F16TOF32, m.dest(OUTPUT, 0, 0x1), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("f16tof32", "unpackHalf2x16(uint(r0.x) & 0xffffu).x" in source, source)

body = m.insn(UADDC, m.dest(TEMP, 0, 0x1), m.dest(TEMP, 0, 0x2), m.src(TEMP, 0), m.src(TEMP, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("uaddc uses uaddCarry", "uaddCarry(" in source, source + fields.get("error", ""))
check("uaddc escalates the version", source.startswith("#version 310 es"), source[:20])

body = m.insn(SWAPC_OP, m.dest(TEMP, 0, 0x1), m.dest(TEMP, 0, 0x2), m.src(TEMP, 0),
              m.src(TEMP, 0), m.src(TEMP, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("swapc reads both sources before writing either", source.count("swapA") >= 2,
      source + fields.get("error", ""))

# The high half of a 32x32 multiply.
body = m.insn(IMUL_OP, m.dest(TEMP, 0, 0x1), m.src_null(), m.src(TEMP, 0), m.src(TEMP, 0))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
proc, fields, _, source = run("glsl", pixel_shader(body))
check("imul high half uses imulExtended", "imulExtended(" in source,
      source + fields.get("error", ""))

# Subroutines: everything before the first label is main, and each label is a
# function of its own. Emitting the stream as one block would run every
# subroutine inline, in order.
body = m.insn(CALL_OP, m.src(m.OPERAND_LABEL, 3))
body += m.insn(MOV, m.dest(OUTPUT, 0), m.src(TEMP, 0))
body += m.insn(RET)
body += m.insn(LABEL_OP, m.src(m.OPERAND_LABEL, 3))
body += m.insn(MOV, m.dest(TEMP, 0), m.src_cb(0, 0))
body += m.insn(RET)
proc, fields, _, source = run("glsl", pixel_shader(body))
check("subroutine becomes a function", "void subroutine3() {" in source,
      source + fields.get("error", ""))
check("subroutine is forward declared", "void subroutine3();" in source, source)
check("call becomes a call", "subroutine3();" in source, source)
check("registers are file scope when subroutines exist",
      source.index("vec4 r0;") < source.index("void subroutine3() {"), source)

# ---------------------------------------------------------------------------
# Compute and geometry
# ---------------------------------------------------------------------------

def compute_shader(body, bindings=(), tgsm=None):
    rdef = m.rdef_chunk(constant_buffers=[], bindings=list(bindings))
    code = m.insn(DCL_THREAD_GROUP, extra=[64, 1, 1])
    if tgsm is not None:
        code += m.insn(DCL_TGSM_RAW, m.dest(m.OPERAND_THREAD_GROUP_SHARED_MEMORY, 0),
                       extra=[tgsm])
    code += m.insn(DCL_TEMPS, extra=[1])
    code += body
    code += m.insn(RET)
    return m.container([rdef, m.shex_chunk([code], stage=5)])


UAV = m.OPERAND_UNORDERED_ACCESS_VIEW
raw_uav = ({"name": "_Result", "type": 8, "dimension": 0, "bind_point": 0},)
body = m.insn(MOV, m.dest(TEMP, 0), m.src(m.OPERAND_INPUT_THREAD_ID, None))
body += m.insn(STORE_RAW, m.dest(UAV, 0, 0x1), m.src(TEMP, 0, (X, X, X, X)),
               m.src(TEMP, 0, (X, X, X, X)))
proc, fields, _, source = run("glsl", compute_shader(body, raw_uav))
check("compute translates", fields.get("ok") == "1", fields.get("error", ""))
check("work group size declared", "layout(local_size_x = 64, local_size_y = 1, "
      "local_size_z = 1) in;" in source, source)
check("storage buffer declared", "buffer _Result_block { uint _Result[]; };" in source, source)
check("thread id aliased once",
      "ivec4 vThreadID = ivec4(uvec4(gl_GlobalInvocationID, 0u));" in source, source)
check("compute escalates the version", source.startswith("#version 310 es"), source[:20])

body = m.insn(SYNC, controls=(1 << 4))
body += m.insn(LD_RAW, m.dest(TEMP, 0, 0x1), m.imm_int(0), m.src(m.OPERAND_RESOURCE, 0))
proc, fields, _, source = run("glsl", compute_shader(
    body, ({"name": "_Source", "type": 7, "dimension": 0, "bind_point": 0},)))
check("sync becomes barrier", "barrier();" in source, source + fields.get("error", ""))
check("read-only buffer is readonly", "readonly buffer _Source_block" in source, source)

body = m.insn(IMM_ATOMIC_IADD, m.dest(TEMP, 0, 0x1), m.dest(UAV, 0, 0x1), m.imm_int(0),
              m.imm_int(1))
proc, fields, _, source = run("glsl", compute_shader(body, raw_uav))
check("imm_atomic_iadd returns the old value", "atomicAdd(_Result[" in source,
      source + fields.get("error", ""))


def geometry_shader():
    isgn = m.signature_chunk([{"name": "TEXCOORD", "index": 0, "register": 0}], b"ISGN")
    osgn = m.signature_chunk([{"name": "COLOR", "index": 0, "register": 0}], b"OSGN")
    code = m.insn(DCL_GS_INPUT_PRIMITIVE, controls=3)
    code += m.insn(DCL_MAXOUT, extra=[3])
    code += m.insn(DCL_GS_OUTPUT_TOPOLOGY, controls=5)
    code += m.insn(DCL_TEMPS, extra=[1])
    vertex_in = m._operand(m.OPERAND_INPUT, [1, 0], swizzle=(X, Y, Z, W))
    code += m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 0), vertex_in)
    code += m.insn(EMIT)
    code += m.insn(CUT)
    code += m.insn(RET)
    return m.container([isgn, osgn, m.shex_chunk([code], stage=2)])


proc, fields, _, source = run("glsl", geometry_shader())
check("geometry translates", fields.get("ok") == "1", fields.get("error", ""))
check("geometry vertex count survives", "max_vertices = 3" in source, source)
check("geometry escalates to 3.20", source.startswith("#version 320 es"), source[:20])
check("geometry input layout", "layout(triangles) in;" in source, source)
check("geometry output layout", "layout(triangle_strip, max_vertices = 3) out;" in source, source)
check("geometry inputs are arrays", "in vec4 vs_TEXCOORD0[];" in source, source)
check("geometry reads per vertex", "vs_TEXCOORD0[1]" in source, source)
check("emit", "EmitVertex();" in source, source)
check("geometry writes its own varying", "out vec4 vs_COLOR0;" in source, source)
check("cut", "EndPrimitive();" in source, source)


def geometry_passthrough():
    """A geometry shader that passes a semantic straight through."""
    isgn = m.signature_chunk([{"name": "TEXCOORD", "index": 0, "register": 0}], b"ISGN")
    osgn = m.signature_chunk([{"name": "TEXCOORD", "index": 0, "register": 0}], b"OSGN")
    code = m.insn(DCL_GS_INPUT_PRIMITIVE, controls=3)
    code += m.insn(DCL_MAXOUT, extra=[3])
    code += m.insn(DCL_GS_OUTPUT_TOPOLOGY, controls=5)
    code += m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 0),
                   m._operand(m.OPERAND_INPUT, [1, 0], swizzle=(X, Y, Z, W)))
    code += m.insn(EMIT)
    code += m.insn(RET)
    return m.container([isgn, osgn, m.shex_chunk([code], stage=2)])


proc, fields, _, source = run("glsl", geometry_passthrough())
# 0.14.27: the output is renamed instead of refused. The vertex stage's name
# stays on the input (the array the vertex stage writes), the output takes gs_.
check("a pass-through geometry varying translates", fields.get("ok") == "1", fields.get("error", ""))
check("the pass-through input keeps the vertex stage's name",
      "in vec4 vs_TEXCOORD0[];" in source, source)
check("the pass-through output takes a distinct name", "out vec4 gs_TEXCOORD0;" in source, source)
check("the output is written under its new name", "gs_TEXCOORD0.xyzw = vs_TEXCOORD0[1].xyzw;" in source, source)

# 0.15.1: single-pass instanced stereo through a geometry stage (grass, fur,
# screen particles). The vertex stage takes the eye from SV_InstanceID but
# hands it on as an ordinary varying, and the geometry stage writes the layer.
def instance_id_vertex():
    isgn = m.signature_chunk([{"name": "POSITION", "index": 0, "register": 0},
                              {"name": "SV_InstanceID", "index": 0, "sv": 8, "register": 1,
                               "component_type": 1, "mask": 1, "rw_mask": 1}], b"ISGN")
    osgn = m.signature_chunk([{"name": "SV_Position", "index": 0, "sv": 1, "register": 0},
                              {"name": "TEXCOORD", "index": 0, "register": 1}], b"OSGN")
    code = m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 0), m._operand(m.OPERAND_INPUT, [0], swizzle=(X, Y, Z, W)))
    code += m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 1, 0x1), m._operand(m.OPERAND_INPUT, [1], swizzle=(X, X, X, X)))
    code += m.insn(RET)
    return m.container([isgn, osgn, m.shex_chunk([code], stage=1)])


proc, fields, _, source = run("glsl-mv-spi", instance_id_vertex())
check("an SPI vertex stage without a layer write translates", fields.get("ok") == "1", fields.get("error", ""))
check("its instance ID carries the view as the eye",
      "ivec4 vInstanceID = ivec4(gl_InstanceID * 2 + int(gl_ViewID_OVR));" in source, source)
proc, fields, _, source = run("glsl-mv", instance_id_vertex())
check("a plain multiview vertex stage keeps gl_InstanceID",
      "ivec4 vInstanceID = ivec4(gl_InstanceID);" in source, source)


def geometry_layer(read_layer):
    inputs = [{"name": "TEXCOORD", "index": 0, "register": 0}]
    if read_layer:
        inputs.append({"name": "SV_RenderTargetArrayIndex", "index": 0, "sv": 4, "register": 1,
                       "component_type": 1, "mask": 1, "rw_mask": 1})
    isgn = m.signature_chunk(inputs, b"ISGN")
    osgn = m.signature_chunk([{"name": "COLOR", "index": 0, "register": 0},
                              {"name": "SV_RenderTargetArrayIndex", "index": 0, "sv": 4, "register": 1,
                               "component_type": 1, "mask": 1, "rw_mask": 0xE}], b"OSGN")
    code = m.insn(DCL_GS_INPUT_PRIMITIVE, controls=3)
    code += m.insn(DCL_MAXOUT, extra=[3])
    code += m.insn(DCL_GS_OUTPUT_TOPOLOGY, controls=5)
    code += m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 0),
                   m._operand(m.OPERAND_INPUT, [1, 0], swizzle=(X, Y, Z, W)))
    layer_source = (m._operand(m.OPERAND_INPUT, [0, 1], swizzle=(X, X, X, X)) if read_layer
                    else m.imm_int(0))
    code += m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 1, 0x1), layer_source)
    code += m.insn(EMIT)
    code += m.insn(RET)
    return m.container([isgn, osgn, m.shex_chunk([code], stage=2)])


proc, fields, _, source = run("glsl-mv", geometry_layer(False))
check("a multiview geometry stage writing the layer translates", fields.get("ok") == "1", fields.get("error", ""))
check("its layer write goes to gl_Layer, routing each primitive to its eye", "gl_Layer" in source and
      "vivify_RTArrayIndexOut" not in source, source)
proc, fields, _, source = run("glsl", geometry_layer(False))
check("a single-view geometry stage still writes gl_Layer", "gl_Layer" in source, source)
proc, fields, _, source = run("glsl-mv", geometry_layer(True))
check("a geometry stage reading the layer translates", fields.get("ok") == "1", fields.get("error", ""))
check("it reads the layer from the vertex stage's view index",
      "ivec4 vRTArrayIndex = ivec4(vivify_ViewIndex[0]);" in source and
      "flat in highp int vivify_ViewIndex[];" in source, source)
check("and does not use gl_ViewID_OVR, which geometry stages lack", "gl_ViewID_OVR" not in source, source)

# The geometry right-eye copy (0.15.12) is for drivers that run a multiview
# geometry stage once, for the left eye. Where the driver has
# EXT_multiview_tessellation_geometry_shader it runs the stage per view, and
# a copy drew every primitive twice in each eye (Aether z-fought, 0.15.31):
# the copy, its second invocation and its layer write are compiled out there.
os.environ["VIVIFY_GEOMETRY_EYE_COPY"] = "1"
proc, fields, _, source = run("glsl-mv", geometry_layer(False))
del os.environ["VIVIFY_GEOMETRY_EYE_COPY"]
check("an eye-copy geometry stage translates", fields.get("ok") == "1", fields.get("error", ""))
check("its copy is only for drivers without per-view geometry stages",
      "#ifdef GL_EXT_multiview_tessellation_geometry_shader\n#define VIVIFY_EYE_COPY 0\n#else\n"
      "#define VIVIFY_EYE_COPY 1\nlayout(invocations = 2) in;\n#endif" in source, source)
check("the copy's move and layer write are behind VIVIFY_EYE_COPY",
      "if (VIVIFY_EYE_COPY != 0) {" in source and "vivify_EyeCopy = VIVIFY_EYE_COPY != 0 ? gl_InvocationID : 0;" in source,
      source)
check("only one unconditional invocations declaration", source.count("layout(invocations") == 1, source)
# The branch for a driver with the extension compiles as well (glslang does
# not define the extension's macro, so the run above compiled the copy).
glslang_compile(source.replace("#ifdef GL_EXT_multiview_tessellation_geometry_shader", "#if 1", 1),
                "eye copy with per-view geometry stages")


def layer_writing_vertex():
    isgn = m.signature_chunk([{"name": "POSITION", "index": 0, "register": 0}], b"ISGN")
    osgn = m.signature_chunk([{"name": "SV_Position", "index": 0, "sv": 1, "register": 0},
                              {"name": "SV_RenderTargetArrayIndex", "index": 0, "sv": 4, "register": 1,
                               "component_type": 1, "mask": 1, "rw_mask": 0xE}], b"OSGN")
    code = m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 0), m._operand(m.OPERAND_INPUT, [0], swizzle=(X, Y, Z, W)))
    code += m.insn(MOV, m.dest(m.OPERAND_OUTPUT, 1, 0x1), m.imm_int(1))
    code += m.insn(RET)
    return m.container([isgn, osgn, m.shex_chunk([code], stage=1)])


proc, fields, _, source = run("glsl-mv", layer_writing_vertex())
check("a layer-writing multiview vertex stage hands the view on",
      "flat out highp int vivify_ViewIndex;" in source and
      "vivify_ViewIndex = int(gl_ViewID_OVR);" in source, source)

# ---------------------------------------------------------------------------
# Unity's program header in front of the container
# ---------------------------------------------------------------------------
#
# This is what made the translator reject every shader in every real bundle:
# a D3D11 sub-program is not a bare DXBC container, Unity writes its own
# binding header first. The container has to be found, not assumed to be at
# offset zero.

prefixed = dx_prefixed = m.unity_program([
    globals_cbuffer([variable("_Color", 0, 16, VECTOR4)], 16),
    m.signature_chunk([{"name": "TEXCOORD", "index": 0, "register": 0}], b"ISGN"),
    m.signature_chunk([{"name": "SV_Target", "index": 0, "register": 0, "rw_mask": 0}], b"OSGN"),
    m.shex_chunk([m.insn(MOV, m.dest(OUTPUT, 0), m.src_cb(0, 0)) + m.insn(RET)], stage=0),
])
proc, fields, _, source = run("glsl", prefixed)
check("a container behind Unity's header still translates", fields.get("ok") == "1",
      fields.get("error", ""))
check("the translated body is the real one", "SV_Target0.xyzw = _Color.xyzw;" in source, source)

proc, fields, _, _ = run("parse", prefixed)
check("the container offset is reported", fields.get("containerOffset") == "24",
      fields.get("containerOffset", "<missing>"))

# A longer prefix still resolves, and one past the scan window does not -- an
# unbounded search would eventually match four bytes of bytecode.
proc, fields, _, _ = run("glsl", m.unity_program([
    m.shex_chunk([m.insn(RET)], stage=0)], prefix=b"\x00" * 512))
check("a long prefix is still found", fields.get("ok") == "1", fields.get("error", ""))

proc, fields, _, _ = run("glsl", m.unity_program([
    m.shex_chunk([m.insn(RET)], stage=0)], prefix=b"\x00" * 4096))
check("a prefix past the scan window is refused", fields.get("ok") == "0", "")

# The refusal has to say what the bytes were, or every shader in every map
# reports the same sentence and there is nothing to work from.
proc, fields, _, _ = run("glsl", b"\x01\x02\x03\x04" * 8)
check("a non-container names its byte count", "32 program byte(s)" in fields.get("error", ""),
      fields.get("error", ""))
check("a non-container dumps its prefix", "01 02 03 04" in fields.get("error", ""),
      fields.get("error", ""))

# ---------------------------------------------------------------------------
# Malformed input
# ---------------------------------------------------------------------------

check("empty file", run("parse", b"")[1].get("ok") == "0")
check("short file", run("parse", b"DXBC")[1].get("ok") == "0")
check("wrong magic", run("parse", b"XXXX" + vertex[4:])[1].get("ok") == "0")

# ---------------------------------------------------------------------------
# Multiview (the Quest's single-pass stereo)
# ---------------------------------------------------------------------------

DCL_INPUT_SGV, DCL_INPUT_PS_SGV = 96, 99
SV_RT_ARRAY_INDEX, SV_INSTANCE_ID = 4, 8

proc, fields, _, source = run("glsl-mv", vertex)
check("multiview vertex translates", fields.get("ok") == "1", fields.get("error", ""))
check("multiview vertex declares two views",
      source.startswith("#version 300 es\n#extension GL_OVR_multiview2 : require\n"
                        "layout(num_views = 2) in;\n"), source[:120])
check("mono vertex is not stereo instanced", fields.get("stereoInstanced") == "0",
      fields.get("stereoInstanced", ""))
proc, fields, _, source = run("glsl", vertex)
check("multiview is off by default", "multiview" not in source and "num_views" not in source,
      source[:120])


def spi_vertex():
    """A PC single-pass instanced vertex program: it reads SV_InstanceID and
    writes the eye (instance & 1) to SV_RenderTargetArrayIndex."""
    isgn = m.signature_chunk([
        {"name": "POSITION", "index": 0, "register": 0},
        {"name": "SV_InstanceID", "index": 0, "register": 1, "sv": SV_INSTANCE_ID,
         "mask": 0x1, "rw_mask": 0x1, "component_type": 1},
    ], b"ISGN")
    osgn = m.signature_chunk([
        {"name": "SV_POSITION", "index": 0, "register": 0, "sv": 1, "rw_mask": 0},
        {"name": "SV_RenderTargetArrayIndex", "index": 0, "register": 1,
         "sv": SV_RT_ARRAY_INDEX, "mask": 0x1, "rw_mask": 0xE, "component_type": 1},
    ], b"OSGN")
    rdef = globals_cbuffer([variable("unity_MatrixVP", 0, 64, MATRIX4)], 64)
    code = []
    code += m.insn(DCL_GLOBAL_FLAGS, controls=1)
    code += m.insn(DCL_CONSTANT_BUFFER, m.src_cb(0, 4))
    code += m.insn(DCL_INPUT, m.dest(INPUT, 0))
    code += m.insn(DCL_INPUT_SGV, m.dest(INPUT, 1, 0x1), extra=[SV_INSTANCE_ID])
    code += m.insn(DCL_OUTPUT_SIV, m.dest(OUTPUT, 0), extra=[1])
    code += m.insn(DCL_OUTPUT_SIV, m.dest(OUTPUT, 1, 0x1), extra=[SV_RT_ARRAY_INDEX])
    code += m.insn(DCL_TEMPS, extra=[1])
    code += m.insn(AND, m.dest(TEMP, 0, 0x1), m.src(INPUT, 1, (X, X, X, X)), m.imm_int(1, 1, 1, 1))
    code += m.insn(MOV, m.dest(OUTPUT, 1, 0x1), m.src(TEMP, 0, (X, X, X, X)))
    code += m.insn(MOV, m.dest(OUTPUT, 0), m.src(INPUT, 0))
    code += m.insn(RET)
    return m.container([rdef, isgn, osgn, m.shex_chunk([code], stage=1)])


spi = spi_vertex()
proc, fields, _, source = run("glsl-mv", spi)
check("SPI vertex translates for multiview", fields.get("ok") == "1", fields.get("error", ""))
check("SPI vertex is recognised", fields.get("stereoInstanced") == "1",
      fields.get("stereoInstanced", ""))
check("SPI instance ID carries the view in bit 0",
      "gl_InstanceID * 2 + int(gl_ViewID_OVR)" in source, source)
check("SPI vertex writes no gl_Layer", "gl_Layer" not in source, source)
check("SPI layer write lands in the dummy", "vivify_RTArrayIndexOut.x = " in source, source)
check("SPI vertex stays at GLSL ES 3.00", source.startswith("#version 300 es\n"), source[:40])
proc, fields, _, source = run("glsl", spi)
check("SPI vertex without multiview translates", fields.get("ok") == "1", fields.get("error", ""))
check("no vertex program writes gl_Layer, which GLSL ES has no vertex form of",
      "gl_Layer" not in source and "gl_InstanceID * 2" not in source, source)

spi_pixel_inputs = [
    {"name": "TEXCOORD", "index": 0, "register": 0, "mask": 0x3, "rw_mask": 0x3},
    {"name": "SV_RenderTargetArrayIndex", "index": 0, "register": 1,
     "sv": SV_RT_ARRAY_INDEX, "mask": 0x1, "rw_mask": 0x1, "component_type": 1},
]
body = []
body += m.insn(DCL_INPUT_PS_SGV, m.dest(INPUT, 1, 0x1), controls=1, extra=[SV_RT_ARRAY_INDEX])
body += m.insn(ITOF, m.dest(OUTPUT, 0), m.src(INPUT, 1, (X, X, X, X)))
eye_pixel = pixel_shader(body, inputs=spi_pixel_inputs, temps=0)
proc, fields, _, source = run("glsl-mv", eye_pixel)
check("eye-index pixel translates for multiview", fields.get("ok") == "1", fields.get("error", ""))
check("eye index reads gl_ViewID_OVR", "int(gl_ViewID_OVR)" in source, source)
check("pixel enables the multiview extension",
      "#extension GL_OVR_multiview2 : require" in source and "num_views" not in source, source)
proc, fields, _, source = run("glsl", eye_pixel)
check("eye-index pixel translates without multiview", fields.get("ok") == "1",
      fields.get("error", ""))
check("eye index is 0 without multiview", "ivec4 vRTArrayIndex = ivec4(0)" in source,
      source)

# A vertex program written without per-eye setup reads unity_StereoMatrixVP
# with the eye index folded to 0: fixed rows 24-27 of UnityStereoGlobals.
# Under multiview each eye must read its own rows (0.16.2; Through The
# Screen's raymarched room projected both eyes from the left eye).
def stereo_globals_vertex():
    isgn = m.signature_chunk([{"name": "POSITION", "index": 0, "register": 0}], b"ISGN")
    osgn = m.signature_chunk([{"name": "SV_POSITION", "index": 0, "register": 0, "sv": 1, "rw_mask": 0}], b"OSGN")
    rdef = m.rdef_chunk(
        constant_buffers=[{"name": "UnityStereoGlobals", "size": 1088, "variables": [
            variable("unity_StereoMatrixP", 0, 128, MATRIX4, elements=2),
            variable("unity_StereoMatrixV", 128, 128, MATRIX4, elements=2),
            variable("unity_StereoMatrixInvV", 256, 128, MATRIX4, elements=2),
            variable("unity_StereoMatrixVP", 384, 128, MATRIX4, elements=2),
            variable("unity_StereoCameraProjection", 512, 128, MATRIX4, elements=2),
            variable("unity_StereoCameraInvProjection", 640, 128, MATRIX4, elements=2),
            variable("unity_StereoWorldToCamera", 768, 128, MATRIX4, elements=2),
            variable("unity_StereoCameraToWorld", 896, 128, MATRIX4, elements=2),
            variable("unity_StereoWorldSpaceCameraPos", 1024, 28, VECTOR4, elements=2),
            variable("unity_StereoScaleOffset", 1056, 32, VECTOR4, elements=2),
        ]}],
        bindings=[{"name": "UnityStereoGlobals", "type": 0, "dimension": 0, "bind_point": 0}])
    code = []
    code += m.insn(DCL_GLOBAL_FLAGS, controls=1)
    code += m.insn(DCL_CONSTANT_BUFFER, m.src_cb(0, 68))
    code += m.insn(DCL_INPUT, m.dest(INPUT, 0))
    code += m.insn(DCL_OUTPUT_SIV, m.dest(OUTPUT, 0), extra=[1])
    code += m.insn(DCL_TEMPS, extra=[1])
    code += m.insn(MUL, m.dest(TEMP, 0), m.src(INPUT, 0, (X, X, X, X)), m.src_cb(0, 24))
    code += m.insn(MAD, m.dest(TEMP, 0), m.src(INPUT, 0, (Y, Y, Y, Y)), m.src_cb(0, 25), m.src(TEMP, 0))
    code += m.insn(MAD, m.dest(TEMP, 0), m.src(INPUT, 0, (Z, Z, Z, Z)), m.src_cb(0, 26), m.src(TEMP, 0))
    code += m.insn(ADD, m.dest(OUTPUT, 0), m.src(TEMP, 0), m.src_cb(0, 27))
    code += m.insn(RET)
    return m.container([rdef, isgn, osgn, m.shex_chunk([code], stage=1)])

proc, fields, _, source = run("glsl-mv", stereo_globals_vertex())
check("fixed-eye vertex translates for multiview", fields.get("ok") == "1", fields.get("error", ""))
check("fixed-eye vertex reads each eye's view-projection rows",
      "StereoMatrixVP[0 + 4 * int(gl_ViewID_OVR)]" in source and "StereoMatrixVP[3 + 4 * int(gl_ViewID_OVR)]" in source,
      source)
proc, fields, _, source = run("glsl", stereo_globals_vertex())
check("fixed-eye vertex without multiview keeps its rows",
      fields.get("ok") == "1" and "gl_ViewID_OVR" not in source, source)

# Separate-eye geometry prototype: the right eye must not silently become
# eye zero, and layer writes must not route into a missing array layer.
for eye, side in enumerate(("left", "right")):
    mode = "glsl-eye-" + side
    for label, data in (("vertex", spi), ("geometry", geometry_layer(True)), ("fragment", eye_pixel)):
        proc, fields, _, source = run(mode, data)
        check(f"{side} eye {label} translates", fields.get("ok") == "1", fields.get("error", ""))
        check(f"{side} eye {label} uses no multiview or layer routing",
              "gl_ViewID_OVR" not in source and "num_views" not in source and "gl_Layer" not in source,
              source)
        if label == "vertex":
            check(f"{side} eye SPI instance numbering", f"gl_InstanceID * 2 + {eye}" in source, source)
        else:
            check(f"{side} eye survives {label} input", f"ivec4 vRTArrayIndex = ivec4({eye});" in source, source)
    proc, fields, _, source = run(mode + "-spi", instance_id_vertex())
    check(f"{side} eye vertex feeding geometry keeps its logical eye",
          fields.get("ok") == "1" and f"gl_InstanceID * 2 + {eye}" in source, source)
    proc, fields, _, source = run(mode, vertex)
    check(f"{side} eye non-SPI vertex keeps normal instancing",
          fields.get("ok") == "1" and "gl_InstanceID * 2" not in source, source)
    for stage in (3, 4):
        unsupported = m.container([m.shex_chunk([m.insn(RET)], stage=stage)])
        proc, fields, _, source = run(mode, unsupported)
        check(f"{side} eye still refuses tessellation stage {stage}",
              fields.get("ok") == "0" and "tessellation" in fields.get("error", ""), fields)
    # Legacy double-wide shaders read the eye from a constant buffer rather
    # than from InstanceID. Both forms need the selected eye, without changing
    # globals used by the game's notes or menu shaders.
    uniform_eye = m.container([
        globals_cbuffer([variable("unity_StereoEyeIndex", 0, 4, SCALAR_INT)], 16),
        m.signature_chunk([{"name": "SV_Target", "register": 0, "sv": 64}], b"OSGN"),
        m.shex_chunk([m.insn(ITOF, m.dest(OUTPUT, 0), m.src_cb(0, 0, (X, X, X, X))) + m.insn(RET)], stage=0)])
    proc, fields, _, source = run(mode, uniform_eye)
    check(f"{side} eye overrides a legacy eye uniform locally",
          fields.get("ok") == "1" and f"unity_StereoEyeIndex = int({eye});" in source and
          "uniform int unity_StereoEyeIndex" not in source, source or fields)

# Camera-owned arrays become single-layer camera textures; actual asset arrays
# retain their dimensions. Check fetch, gather, integer load and size queries.
for side in ("left", "right"):
    for name in ("_CameraDepthTexture", "_CameraDepthNormalsTexture", "_CameraMotionVectorsTexture", "_CameraOpaqueTexture", "_GrabTexture", "_MainTex", "_Atlas"):
        code = pixel_shader(m.insn(SAMPLE, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0)), textures=((name, 5),))
        for suffix in ("", "-blit"):
            _, f, _, source = run("glsl-eye-" + side + suffix, code)
            lowered = name not in ("_MainTex", "_Atlas") or (name == "_MainTex" and suffix == "-blit")
            shape, coord = ("2D", "xy") if lowered else ("2DArray", "xyz")
            check(f"{side}{suffix} {name} has correct texture shape", f.get("ok") == "1" and
                  f"sampler{shape} {name};" in source and f"texture({name}, vs_TEXCOORD0.{coord})" in source, source or f)
    operations = [
        ("lod", m.insn(SAMPLE_L, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0), m.imm_float(0)), "textureLod(_CameraDepthTexture, vs_TEXCOORD0.xy, 0.0)"),
        ("gather", m.insn(GATHER4, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0)), "textureGather(_CameraDepthTexture, vs_TEXCOORD0.xy, 0)"),
        ("load", m.insn(LD, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0)), "texelFetch(_CameraDepthTexture, ivec2("),
        ("size", m.insn(RESINFO, m.dest(OUTPUT, 0), m.imm_int(0), m.src(RESOURCE, 0), controls=1), "textureSize(_CameraDepthTexture, 0).y, 1, 1"),
    ]
    for label, body, expected in operations:
        _, f, _, source = run("glsl-eye-" + side, pixel_shader(body, textures=(("_CameraDepthTexture", 5),)))
        check(f"{side} mono camera array {label} preserves addressing", f.get("ok") == "1" and expected in source, source or f)

# A screen grab declared 2D in a multiview program is the two-layer grab array
# on the Quest: it is sampled at the drawing eye's layer (0.15.36). Asset
# textures and grabs already declared as arrays keep their shapes.
for name, dimension, promoted in (("_GrabTexture", 4, True), ("_CapturedScene", 4, True),
                                  ("_MainTex", 4, False), ("_GrabTexture", 5, False)):
    code = pixel_shader(m.insn(SAMPLE, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0)),
                        textures=((name, dimension),))
    _, f, _, source = run("glsl-mv", code)
    if promoted:
        ok = (f"sampler2DArray {name};" in source and
              f"texture({name}, vec3(vs_TEXCOORD0.xy, vivify_ViewLayer))" in source and
              "float vivify_ViewLayer = float(gl_ViewID_OVR);" in source and
              "#extension GL_OVR_multiview2 : require" in source)
    else:
        ok = "vivify_ViewLayer" not in source
    check(f"multiview {name} (dimension {dimension}) {'reads the eye layer' if promoted else 'keeps its shape'}",
          f.get("ok") == "1" and ok, source or f)
    _, f, _, source = run("glsl", code)
    check(f"single-view {name} (dimension {dimension}) is not layered",
          f.get("ok") == "1" and "vivify_ViewLayer" not in source, source or f)
grab_operations = [
    ("lod", m.insn(SAMPLE_L, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0), m.imm_float(0)),
     "textureLod(_GrabTexture, vec3(vs_TEXCOORD0.xy, vivify_ViewLayer), 0.0)"),
    ("gather", m.insn(GATHER4, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0), m.src(SAMPLER_T, 0)),
     "textureGather(_GrabTexture, vec3(vs_TEXCOORD0.xy, vivify_ViewLayer), 0)"),
    ("load", m.insn(LD, m.dest(OUTPUT, 0), m.src(INPUT, 0), m.src(RESOURCE, 0)),
     ", int(vivify_ViewLayer)), "),
    ("size", m.insn(RESINFO, m.dest(OUTPUT, 0), m.imm_int(0), m.src(RESOURCE, 0), controls=1),
     "textureSize(_GrabTexture, 0).y"),
]
for label, body, expected in grab_operations:
    _, f, _, source = run("glsl-mv", pixel_shader(body, textures=(("_GrabTexture", 4),)))
    check(f"multiview grab {label} reads the eye layer", f.get("ok") == "1" and expected in source, source or f)

# A Direct3D-built ComputeGrabScreenPos bakes the top-down grab convention as
# a (0.5, -0.5) multiply; with flipScreenCopyY (set for passes that read a
# GrabPass) the -0.5 becomes +0.5, OpenGL's convention (0.15.40). Other
# constants, and every program without the option, are left alone.
os.environ["VIVIFY_FLIP_SCREEN_COPY"] = "1"
flip_cases = [
    ("xzw lanes", m.insn(MUL, m.dest(OUTPUT, 0, 0xd), m.src(INPUT, 0), m.imm_float(0.5, 0.5, -0.5, 0.5)),
     "vec3(0.5, 0.5, 0.5)", True),
    ("xy lanes", m.insn(MUL, m.dest(OUTPUT, 0, 0x3), m.src(INPUT, 0), m.imm_float(0.5, -0.5, 0.0, 0.0)),
     "vec2(0.5, 0.5)", True),
    ("two negative lanes", m.insn(MUL, m.dest(OUTPUT, 0, 0x3), m.src(INPUT, 0), m.imm_float(-0.5, -0.5, 0.0, 0.0)),
     "vec2(-0.5, -0.5)", False),
    ("other constant", m.insn(MUL, m.dest(OUTPUT, 0, 0x3), m.src(INPUT, 0), m.imm_float(0.25, -0.5, 0.0, 0.0)),
     "vec2(0.25, -0.5)", False),
]
for label, body, expected, _ in flip_cases:
    _, f, _, source = run("glsl", pixel_shader(body, textures=()))
    check(f"screen-copy flip: {label}", f.get("ok") == "1" and expected in source, source or f)
del os.environ["VIVIFY_FLIP_SCREEN_COPY"]
_, f, _, source = run("glsl", pixel_shader(flip_cases[1][1], textures=()))
check("screen-copy flip is off by default", f.get("ok") == "1" and "vec2(0.5, -0.5)" in source, source or f)

glslang_enabled = False
truncation_failures = 0
for length in range(0, len(vertex)):
    proc, fields, _, _ = run("parse", vertex[:length])
    if proc.returncode != 0 or fields.get("ok") != "0":
        truncation_failures += 1
check("every truncation is rejected cleanly", truncation_failures == 0,
      "%d prefixes misbehaved" % truncation_failures)

random.seed(20260827)
corruption_failures = 0
sources = [vertex, pixel_shader(m.insn(SAMPLE, m.dest(OUTPUT, 0), m.src(INPUT, 0),
                                       m.src(RESOURCE, 0), m.src(SAMPLER_T, 0)), temps=0)]
for trial in range(400):
    data = bytearray(random.choice(sources))
    for _ in range(random.randint(1, 6)):
        data[random.randrange(len(data))] = random.randrange(256)
    for mode in ("parse", "disasm", "glsl"):
        proc, _, _, _ = run(mode, bytes(data))
        # UBSan reports and carries on (exit 0), so its output counts too:
        # an out-of-bounds read of kComponentNames hid behind a clean exit.
        if proc.returncode != 0 or b"runtime error" in proc.stderr or b"AddressSanitizer" in proc.stderr:
            corruption_failures += 1
            if corruption_failures <= 3:
                print("   corrupted %s trial %d exited %d: %s" %
                      (mode, trial, proc.returncode,
                       proc.stderr.decode("utf-8", errors="replace")[:400]))
check("corrupted containers never crash", corruption_failures == 0,
      "%d runs crashed" % corruption_failures)

# Fuzzer finds, kept as fixtures so they stay fixed. Each must be refused or
# translated without a sanitizer report.
fixtures = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")
for name in sorted(os.listdir(fixtures)) if os.path.isdir(fixtures) else []:
    with open(os.path.join(fixtures, name), "rb") as handle:
        data = handle.read()
    for mode in ("glsl", "glsl-mv"):
        proc, _, _, _ = run(mode, data)
        clean = proc.returncode in (0, 1) and b"runtime error" not in proc.stderr and \
            b"AddressSanitizer" not in proc.stderr
        check("fixture %s (%s) is handled cleanly" % (name, mode), clean,
              proc.stderr.decode("utf-8", errors="replace")[:400])

# Packed SV_RenderTargetArrayIndex + SV_IsFrontFace in the same pixel input register.
packed_body = []
packed_body += m.insn(ITOF, m.dest(TEMP, 0, 0x3), m.src(INPUT, 0, (X, Y, X, X)))
packed_body += m.insn(MOV, m.dest(OUTPUT, 0, 0xf), m.src(TEMP, 0, (X, Y, X, Y)))
packed_shader = pixel_shader(
    packed_body,
    inputs=[
        {"name": "SV_RenderTargetArrayIndex", "index": 0, "register": 0, "sv": 4, "component_type": 1, "mask": 0x1, "rw_mask": 0x1},
        {"name": "SV_IsFrontFace", "index": 0, "register": 0, "sv": 9, "component_type": 1, "mask": 0x2, "rw_mask": 0x2},
    ],
    temps=1,
)
_, fields, _, source = run("glsl-mv", packed_shader)
check("packed eye/face pixel input translates", fields.get("ok") == "1", fields.get("error", ""))
check("packed eye/face splits lanes into vPackedEyeFace0",
      "ivec4 vPackedEyeFace0 = ivec4(vRTArrayIndex.x, vFrontFace.x, 0, 0);" in source, source)

# Structured buffer stride 56 ABI (unity_ParticleInstanceData).
DCL_RESOURCE_STRUCTURED, LD_STRUCTURED = 162, 167
part_code = []
part_code += m.insn(DCL_RESOURCE_STRUCTURED, m.dest(RESOURCE, 0), extra=[56])
part_code += m.insn(DCL_OUTPUT, m.dest(OUTPUT, 0))
part_code += m.insn(DCL_TEMPS, extra=[1])
part_code += m.insn(LD_STRUCTURED, m.dest(TEMP, 0, 0x1), m.imm_int(2), m.imm_int(16),
                    m.src(RESOURCE, 0, (X, X, X, X)))
part_code += m.insn(MOV, m.dest(OUTPUT, 0, 0xf), m.src(TEMP, 0, (X, X, X, X)))
part_code += m.insn(RET)
part_shader = m.container([
    m.rdef_chunk(
        constant_buffers=[],
        bindings=[{"name": "unity_ParticleInstanceData", "type": 5, "dimension": 11, "bind_point": 0}],
    ),
    m.signature_chunk([{"name": "SV_Position", "index": 0, "register": 0, "sv": 1, "mask": 0xf, "rw_mask": 0xf}], b"ISGN"),
    m.signature_chunk([{"name": "SV_Target", "index": 0, "register": 0, "mask": 0xf, "rw_mask": 0}], b"OSGN"),
    m.shex_chunk([part_code], stage=0),
])
_, fields, _, source = run("glsl", part_shader)
check("unity_ParticleInstanceData stride-56 translates", fields.get("ok") == "1", fields.get("error", ""))
check("unity_ParticleInstanceData uses HLSLcc 14-word struct ABI",
      "struct unity_ParticleInstanceData_type { uint value[14]; };" in source and
      "unity_ParticleInstanceData_buf[2u].value[(16u >> 2u) + 0u]" in source, source)

# Scalar uniform int packing (AreaLit/LightMesh _LightTexIndex/_LightChannel/_CustomColors):
# multi-component mov/movc/itof over integerTyped uniforms must emit ivecN(...) directly
# instead of floatBitsToInt(vecN(intBitsToFloat(...))), avoiding subnormal FTZ and -1 NaN
# canonicalization on Adreno GPUs.
SCALAR_UINT = {"class": 0, "type": 19, "rows": 1, "columns": 1}
int_pack_body = []
int_pack_body += m.insn(MOV, m.dest(TEMP, 0, 0xc), m.src_cb(0, 0, (X, X, X, Y)))
int_pack_body += m.insn(MOVC, m.dest(TEMP, 1, 0x7), m.src_cb(0, 0, (Z, Z, Z, Z)),
                        m.src(TEMP, 0, (Z, W, Z, Z)), m.src(TEMP, 0, (W, Z, W, W)))
int_pack_body += m.insn(ITOF, m.dest(TEMP, 2, 0x3), m.src_cb(0, 0, (X, Y, X, X)))
int_pack_body += m.insn(MOV, m.dest(TEMP, 3, 0x3), m.src_cb(0, 0, (W, X, X, X)))
int_pack_body += m.insn(UTOF, m.dest(TEMP, 4, 0x3), m.src_cb(0, 0, (W, X, X, X)))
int_pack_body += m.insn(MOV, m.dest(OUTPUT, 0, 0xf), m.src(TEMP, 2, (X, Y, X, Y)))
int_pack_shader = pixel_shader(
    int_pack_body,
    variables=(
        variable("_LightTexIndex", 0, 4, SCALAR_INT),
        variable("_LightChannel", 4, 4, SCALAR_INT),
        variable("_CustomColors", 8, 4, SCALAR_INT),
        variable("_LightFlags", 12, 4, SCALAR_UINT),
    ),
    size=16,
    textures=(),
    temps=5,
)
_, fields, _, source = run("glsl", int_pack_shader)
check("uniform int scalar packing translates", fields.get("ok") == "1", fields.get("error", ""))
check("uniform int mov emits direct ivec2 without float round-trip",
      "r0.zw = ivec2(_LightTexIndex, _LightChannel);" in source and
      "intBitsToFloat(_LightTexIndex)" not in source and
      "intBitsToFloat(_LightChannel)" not in source, source)
check("uniform int movc selector emits direct ivec3 without float round-trip",
      "ivec3(_CustomColors, _CustomColors, _CustomColors)" in source and
      "intBitsToFloat(_CustomColors)" not in source, source)
check("uniform int itof emits direct ivec2 without float round-trip",
      "vec2(ivec2(_LightTexIndex, _LightChannel))" in source, source)
check("uniform uint+int utof emits direct uvec2 without float round-trip",
      "vec2(uvec2(uint(_LightFlags), uint(_LightTexIndex)))" in source and
      "BitsToFloat(_LightFlags)" not in source and "floatBitsToUint(" not in source, source)

# Mixed int + float uniform packing must still unwrap the int lane directly.
mixed_pack_body = []
mixed_pack_body += m.insn(MOV, m.dest(TEMP, 0, 0x3), m.src_cb(0, 0, (X, Y, X, X)))
mixed_pack_body += m.insn(MOV, m.dest(OUTPUT, 0, 0xf), m.src(TEMP, 0, (X, Y, X, Y)))
mixed_pack_shader = pixel_shader(
    mixed_pack_body,
    variables=(
        variable("_LightTexIndex", 0, 4, SCALAR_INT),
        variable("_Gain", 4, 4, SCALAR),
    ),
    size=16,
    textures=(),
    temps=1,
)
_, fields, _, source = run("glsl", mixed_pack_shader)
check("mixed int+float uniform mov unwraps int lane directly",
      fields.get("ok") == "1" and "r0.xy = ivec2(_LightTexIndex, floatBitsToInt(_Gain));" in source,
      source)

if GLSLANG is None:
    print("note: glslangValidator not installed; translated programs were not compiled")
else:
    for label, log, source in glslang_failures[:int(os.environ.get("GLSLANG_SHOW", "5"))]:
        print("glslang rejected %s:\n%s\n--- source ---\n%s" % (label, log, source))
    check("every translated program compiles as GLSL ES (%d compiled)" % glslang_checked,
          not glslang_failures, "%d rejected" % len(glslang_failures))

print("\n%d passed, %d failed" % (passed, failed))
sys.exit(1 if failed else 0)

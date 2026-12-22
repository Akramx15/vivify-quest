#!/usr/bin/env python3
"""Geometry-stage lowering (src/VivifyGeometryLowering.cpp).

Lowers hand-written vertex/geometry pairs shaped like the converter's output
(a wireframe and an exploding-triangles stage under multiview, with the
converter's per-eye copy blocks) and checks with glslangValidator that the
lowered vertex program compiles and links with the fragment program. Shapes
the lowering must refuse are checked too. Where EGL and a GLES 3.2 driver are
installed (libegl-dev libgles-dev libegl-mesa0), each V4 program is also run
against the pair it came from and must draw the same primitives
(gl_compare.cpp); VIVIFY_REQUIRE_GL=1 makes a missing driver a failure.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

VS = """#version 320 es
#extension GL_OVR_multiview2 : require
layout(num_views = 2) in;
precision highp float;
precision highp int;
in vec4 in_POSITION0;
out vec4 vs_TEXCOORD1;
flat out highp int vivify_ViewIndex;
uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4];
layout(std140) uniform UnityStereoGlobals { vec4 vivify_cb_UnityStereoGlobals[68]; };
void main() {
  vivify_ViewIndex = int(gl_ViewID_OVR);
  vec4 world = hlslcc_mtx4x4unity_ObjectToWorld[0] * in_POSITION0.x + hlslcc_mtx4x4unity_ObjectToWorld[1] * in_POSITION0.y +
      hlslcc_mtx4x4unity_ObjectToWorld[2] * in_POSITION0.z + hlslcc_mtx4x4unity_ObjectToWorld[3];
  vs_TEXCOORD1 = world;
  int row = 24 + 4 * int(gl_ViewID_OVR);
  gl_Position = vivify_cb_UnityStereoGlobals[row] * world.x + vivify_cb_UnityStereoGlobals[row + 1] * world.y +
      vivify_cb_UnityStereoGlobals[row + 2] * world.z + vivify_cb_UnityStereoGlobals[row + 3] * world.w;
  return;
}
"""

GS_HEAD = """#version 320 es
#extension GL_OVR_multiview2 : enable
#extension GL_EXT_multiview_tessellation_geometry_shader : enable
#ifdef GL_EXT_multiview_tessellation_geometry_shader
layout(num_views = 2) in;
#endif
precision highp float;
precision highp int;
in vec4 vs_TEXCOORD1[];
flat in highp int vivify_ViewIndex[];
out vec4 gs_TEXCOORD1;
out vec4 vs_TEXCOORD2;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
uniform float _WireThickness;
#ifdef GL_EXT_multiview_tessellation_geometry_shader
#define VIVIFY_EYE_COPY 0
#else
#define VIVIFY_EYE_COPY 1
layout(invocations = 2) in;
#endif
layout(std140) uniform UnityStereoGlobals { vec4 vivify_cb_UnityStereoGlobals[68]; };
"""

EYE_COPY = """  if (VIVIFY_EYE_COPY != 0) {
    if (vivify_EyeCopy != 0) gl_Position = vivify_LeftToRight * gl_Position;
    gl_Layer = vivify_EyeCopy;
  }
"""

def emit(i, one_hot):
    return (f"  gl_Position = gl_in[{i}].gl_Position;\n"
            f"  gs_TEXCOORD1 = vec4({one_hot}, 1.0 / gl_in[{i}].gl_Position.w);\n"
            f"  vs_TEXCOORD2 = vs_TEXCOORD1[{i}] * _WireThickness;\n" + EYE_COPY + "  EmitVertex();\n")

GS_WIREFRAME = GS_HEAD + """void main() {
  int vivify_EyeCopy = VIVIFY_EYE_COPY != 0 ? gl_InvocationID : 0;
  mat4 vivify_LeftToRight = mat4(vivify_cb_UnityStereoGlobals[28], vivify_cb_UnityStereoGlobals[29], vivify_cb_UnityStereoGlobals[30], vivify_cb_UnityStereoGlobals[31]);
""" + emit(0, "1.0, 0.0, 0.0") + emit(1, "0.0, 1.0, 0.0") + emit(2, "0.0, 0.0, 1.0") + "  return;\n}\n"

GS_EXPLODE = GS_HEAD + """void main() {
  int vivify_EyeCopy = VIVIFY_EYE_COPY != 0 ? gl_InvocationID : 0;
  mat4 vivify_LeftToRight = mat4(vivify_cb_UnityStereoGlobals[28], vivify_cb_UnityStereoGlobals[29], vivify_cb_UnityStereoGlobals[30], vivify_cb_UnityStereoGlobals[31]);
  vec4 centre = (gl_in[0].gl_Position + gl_in[1].gl_Position + gl_in[2].gl_Position) / 3.0;
  if (vivify_ViewIndex[0] < 0) return;
""" + "".join(
    f"  gl_Position = gl_in[{i}].gl_Position + (gl_in[{i}].gl_Position - centre) * _WireThickness;\n"
    f"  gs_TEXCOORD1 = vs_TEXCOORD1[{i}];\n  vs_TEXCOORD2 = centre;\n" + EYE_COPY + "  EmitVertex();\n"
    for i in range(3)) + "  EndPrimitive();\n  return;\n}\n"

GS_LOOP = GS_HEAD + """void main() {
  int vivify_EyeCopy = VIVIFY_EYE_COPY != 0 ? gl_InvocationID : 0;
  mat4 vivify_LeftToRight = mat4(vivify_cb_UnityStereoGlobals[28], vivify_cb_UnityStereoGlobals[29], vivify_cb_UnityStereoGlobals[30], vivify_cb_UnityStereoGlobals[31]);
  for (int i = 0; i < 3; i++) {
    gl_Position = gl_in[i].gl_Position;
    gs_TEXCOORD1 = vec4(float(i == 0), float(i == 1), float(i == 2), 1.0 / gl_in[i].gl_Position.w);
    vs_TEXCOORD2 = vs_TEXCOORD1[i] * _WireThickness;
    EmitVertex();
  }
  EndPrimitive();
  return;
}
"""

FS = """#version 320 es
precision highp float;
precision highp int;
in vec4 gs_TEXCOORD1;
in vec4 vs_TEXCOORD2;
layout(location = 0) out vec4 SV_Target0;
void main() {
  SV_Target0 = vec4(min(min(gs_TEXCOORD1.x, gs_TEXCOORD1.y), gs_TEXCOORD1.z) * gs_TEXCOORD1.w) + vs_TEXCOORD2 * 0.0;
}
"""

REFUSED = {
    "four vertices": GS_WIREFRAME.replace("max_vertices = 3", "max_vertices = 4"),
    "a dynamic loop": GS_WIREFRAME.replace("  return;\n}\n", "  while (true) {}\n  return;\n}\n"),
    "points in": GS_WIREFRAME.replace("layout(triangles) in;", "layout(points) in;"),
}


GLSLANG = shutil.which("glslangValidator")


def glslang(*paths):
    """Compiles and links with glslangValidator; None when it is not installed."""
    if not GLSLANG:
        return None
    return subprocess.run([GLSLANG, "-l", *paths], capture_output=True, text=True)


# Geometry CPU Patch V4 fixtures: (label, vertex, geometry, fragment, signature).
VS_POINTS = VS.replace("in vec4 in_POSITION0;\n", "in vec4 in_POSITION0;\nin vec4 in_COLOR0;\n").replace(
    "vs_TEXCOORD1 = world;", "vs_TEXCOORD1 = world * in_COLOR0.x;")
# Triangles in, with a colour and a UV the geometry stage needs per corner.
VS_CORNER = VS.replace("in vec4 in_POSITION0;\n", "in vec4 in_POSITION0;\nin vec4 in_COLOR0;\nin vec2 in_TEXCOORD0;\n").replace(
    "vs_TEXCOORD1 = world;", "vs_TEXCOORD1 = world * in_COLOR0.x + vec4(in_TEXCOORD0, 0.0, 0.0);")
# Five streams besides the position: more than the free channels carry.
VS_CROWDED = VS.replace("in vec4 in_POSITION0;\n", "in vec4 in_POSITION0;\nin vec3 in_NORMAL0;\nin vec4 in_TANGENT0;\n"
                        "in vec4 in_COLOR0;\nin vec2 in_TEXCOORD0;\nin vec2 in_TEXCOORD1;\n").replace(
    "vs_TEXCOORD1 = world;",
    "vs_TEXCOORD1 = world + vec4(in_NORMAL0, 0.0) + in_TANGENT0 + in_COLOR0 + vec4(in_TEXCOORD0, in_TEXCOORD1);")


def gs_with(layout_in, layout_out, body):
    head = GS_HEAD.replace("layout(triangles) in;", f"layout({layout_in}) in;").replace(
        "layout(triangle_strip, max_vertices = 3) out;", layout_out)
    return head + """void main() {
  int vivify_EyeCopy = VIVIFY_EYE_COPY != 0 ? gl_InvocationID : 0;
  mat4 vivify_LeftToRight = mat4(vivify_cb_UnityStereoGlobals[28], vivify_cb_UnityStereoGlobals[29], vivify_cb_UnityStereoGlobals[30], vivify_cb_UnityStereoGlobals[31]);
""" + body + "  return;\n}\n"


def put(pos, tex1, tex2="vec4(0.0)"):
    return (f"  gl_Position = {pos};\n  gs_TEXCOORD1 = {tex1};\n  vs_TEXCOORD2 = {tex2};\n" + EYE_COPY +
            "  EmitVertex();\n")


# Unity's stereo-instanced variant (0.17.0): the eye goes to gl_Layer, which
# multiview ignores, and every instanced program declares the instancing
# array size in a preprocessor block.
INSTANCING_BLOCK = ("#ifndef UNITY_RUNTIME_INSTANCING_ARRAY_SIZE\n#define UNITY_RUNTIME_INSTANCING_ARRAY_SIZE 2\n#endif\n"
                    "layout(std140) uniform UnityInstancing_PerDraw0 { vec4 vivify_cb_UnityInstancing_PerDraw0"
                    "[8 * UNITY_RUNTIME_INSTANCING_ARRAY_SIZE]; };\n")


def stereo_instanced_gs():
    head = gs_with("triangles", "layout(triangle_strip, max_vertices = 3) out;", "")
    head = head[:head.index("void main() {")].replace("uniform float _WireThickness;\n",
                                                        "uniform float _WireThickness;\n" + INSTANCING_BLOCK)
    body = "".join(f"  gl_Position = gl_in[{i}].gl_Position + vivify_cb_UnityInstancing_PerDraw0[0] * 0.0;\n"
                   f"  gs_TEXCOORD1 = vs_TEXCOORD1[{i}];\n  vs_TEXCOORD2 = vec4(0.0);\n"
                   f"  gl_Layer = vivify_ViewIndex[0];\n  EmitVertex();\n" for i in range(3))
    return head + "void main() {\n" + body + "  return;\n}\n"


VS_INSTANCED = VS.replace("uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4];\n",
                          "uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4];\n" + INSTANCING_BLOCK)

# The shape a compiled loop has (DXBC has no other): grass blades.
GS_COMPILED_LOOP = gs_with("triangles", "layout(triangle_strip, max_vertices = 8) out;",
                           "  ivec4 r0;\n  r0.x = 0;\n  while (true) {\n    r0.y = (r0.x >= 3) ? -1 : 0;\n"
                           "    if (r0.y != 0) break;\n" +
                           put("gl_in[0].gl_Position + vec4(0.1, 0.2, 0.0, 0.0) * float(r0.x)", "vec4(float(r0.x))",
                               "vs_TEXCOORD1[r0.x % 3]") +
                           put("gl_in[1].gl_Position + vec4(0.1, 0.2, 0.0, 0.0) * float(r0.x)", "vec4(1.0)") +
                           "    r0.x = r0.x + 1;\n  }\n" +
                           put("gl_in[2].gl_Position", "vec4(0.5)", "vs_TEXCOORD1[2]"))
# A UV and a normal at every corner, a tangent the geometry stage reads at
# corner 0 only.
VS_PACKED = VS.replace("in vec4 in_POSITION0;\n", "in vec4 in_POSITION0;\nin vec4 in_TEXCOORD0;\nin vec4 in_NORMAL0;\n"
                       "in vec4 in_TANGENT0;\nout vec4 vs_UV;\nout vec4 vs_NORMAL;\nout vec4 vs_TANGENT;\n").replace(
    "  vs_TEXCOORD1 = world;\n",
    "  vs_TEXCOORD1 = world;\n  vs_UV = vec4(0.0);\n  vs_UV.xy = in_TEXCOORD0.xy;\n  vs_NORMAL = vec4(0.0);\n"
    "  vs_NORMAL.xyz = in_NORMAL0.xyz;\n  vs_TANGENT.xyzw = in_TANGENT0.xyzw;\n")
GS_PACKED = GS_WIREFRAME.replace("in vec4 vs_TEXCOORD1[];\n", "in vec4 vs_TEXCOORD1[];\nin vec4 vs_UV[];\nin vec4 vs_NORMAL[];\n"
                                 "in vec4 vs_TANGENT[];\n")
for corner in range(3):
    GS_PACKED = GS_PACKED.replace(
        f"vs_TEXCOORD2 = vs_TEXCOORD1[{corner}] * _WireThickness;",
        f"vs_TEXCOORD2 = vec4(vs_UV[{corner}].xy, 0.0, 0.0) + vec4(vs_NORMAL[{corner}].xyz, 0.0) + vs_TANGENT[0].xyzw;")

# Everything at every corner, as 42-flux's lit dissolve pass: 18 floats, which
# fills the free channels to the last one. Two more UVs reach only varyings
# the geometry stage never reads.
VS_PACKED_FULL = VS_PACKED.replace("in vec4 in_NORMAL0;\n", "in vec4 in_TEXCOORD1;\nin vec4 in_TEXCOORD2;\nin vec4 in_NORMAL0;\n"
                                   "out vec4 vs_UNREAD;\n").replace(
    "  vs_UV.xy = in_TEXCOORD0.xy;\n",
    "  vs_UV.xy = in_TEXCOORD0.xy;\n  vs_UV.zw = in_TEXCOORD1.xy;\n  vs_UNREAD = vec4(0.0);\n"
    "  vs_UNREAD.xy = in_TEXCOORD2.xy;\n")
GS_PACKED_FULL = GS_PACKED
for corner in range(3):
    GS_PACKED_FULL = GS_PACKED_FULL.replace("vs_TANGENT[0].xyzw;", f"vs_TANGENT[{corner}].wxyz;", 1)

V4_CASES = [
    ("v4 stereo-instanced gl_Layer and instancing block", VS, stereo_instanced_gs(),
     "in=triangles out=triangle_strip max=3"),
    ("v4 instancing block in both stages", VS_INSTANCED, stereo_instanced_gs(),
     "in=triangles out=triangle_strip max=3"),
    ("v4 wireframe", VS, GS_WIREFRAME, "in=triangles out=triangle_strip max=3"),
    ("v4 exploding triangles", VS, GS_EXPLODE, "in=triangles out=triangle_strip max=3"),
    ("v4 bounded loop", VS, GS_LOOP, "in=triangles out=triangle_strip max=3"),
    ("v4 point sprites", VS_POINTS, gs_with("points", "layout(triangle_strip, max_vertices = 4) out;", "".join(
        put(f"gl_in[0].gl_Position + vec4({x}, {y}, 0.0, 0.0) * _WireThickness", f"vec4({u}, {v}, 0.0, 1.0)",
            "vs_TEXCOORD1[0]")
        for x, y, u, v in ((-1, -1, 0, 0), (1, -1, 1, 0), (-1, 1, 0, 1), (1, 1, 1, 1)))),
     "in=points out=triangle_strip max=4"),
    ("v4 line extrusion", VS, gs_with("lines", "layout(triangle_strip, max_vertices = 4) out;", "".join(
        put(f"gl_in[{i}].gl_Position + vec4(0.0, {d}, 0.0, 0.0) * _WireThickness", f"vec4(float({i}), {d}, 0.0, 1.0)")
        for i, d in ((0, -1.0), (0, 1.0), (1, -1.0), (1, 1.0)))),
     "in=lines out=triangle_strip max=4"),
    ("v4 lines to line strip", VS, gs_with("lines", "layout(line_strip, max_vertices = 2) out;", "".join(
        put(f"gl_in[{i}].gl_Position", "vec4(1.0)") for i in range(2))), "in=lines out=line_strip max=2"),
    ("v4 triangle to points", VS, gs_with("triangles", "layout(points, max_vertices = 3) out;",
                                          "  for (int i = 0; i < 3; i++) {\n" + put("gl_in[i].gl_Position", "vec4(1.0)") +
                                          "    EndPrimitive();\n  }\n"), "in=triangles out=points max=3"),
    ("v4 two primitives", VS, gs_with("triangles", "layout(triangle_strip, max_vertices = 6) out;",
                                      "".join(put(f"gl_in[{i}].gl_Position", "vec4(1.0)") for i in range(3)) +
                                      "  EndPrimitive();\n" +
                                      "".join(put(f"gl_in[{i}].gl_Position * 0.5", "vec4(0.5)") for i in (2, 1, 0)) +
                                      "  EndPrimitive();\n"), "in=triangles out=triangle_strip max=6 step=3"),
    ("v4 conditional emission", VS, gs_with("triangles", "layout(triangle_strip, max_vertices = 6) out;",
                                            "  if (vs_TEXCOORD1[0].w > 0.0) {\n" +
                                            "".join(put(f"gl_in[{i}].gl_Position", "vec4(1.0)") for i in range(3)) +
                                            "  }\n  EndPrimitive();\n" +
                                            "  for (int j = 0; j < 2; j++) {\n    for (int i = 0; i <= 1; ++i) {\n" +
                                            put("gl_in[i + j].gl_Position", "vec4(float(i))") + "    }\n  }\n"),
     "in=triangles out=triangle_strip max=6"),
    ("v4 per-corner colour and UV", VS_CORNER, GS_WIREFRAME, "in=triangles out=triangle_strip max=3 corner=color+uv0"),
    # Loops that are not unrolled run in the vertex stage (0.17.0).
    ("v4 compiled loop", VS, GS_COMPILED_LOOP, "in=triangles out=triangle_strip max=8"),
    # The corner is picked in words: Mesa's software driver reads one corner
    # for every "[r0.x % 3]" of a geometry input in a loop it cannot unroll.
    ("v4 data-dependent loop", VS, GS_COMPILED_LOOP.replace(
        "vs_TEXCOORD1[r0.x % 3]",
        "(r0.x == 0 ? vs_TEXCOORD1[0] : r0.x == 1 ? vs_TEXCOORD1[1] : vs_TEXCOORD1[2])").replace("r0.x >= 3", "r0.x >= (vs_TEXCOORD1[0].x > 0.0 ? 3 : 1)"),
     "in=triangles out=triangle_strip max=8"),
    ("v4 loop over the unroll limit", VS, GS_LOOP.replace("i < 3", "i < 40"), "in=triangles out=triangle_strip max=3"),
    ("v4 loop that changes its counter", VS, GS_LOOP.replace("i < 3", "i < 6").replace("[i]", "[i / 2]").replace(
        "EmitVertex();\n  }", "EmitVertex();\n    i += 1;\n  }"), "in=triangles out=triangle_strip max=3"),
    ("v4 early loop exit", VS, GS_LOOP.replace("EmitVertex();\n  }", "EmitVertex();\n    if (i == 2) break;\n  }"),
     "in=triangles out=triangle_strip max=3"),
    # One strip that a loop goes on with: its elements are not every third.
    ("v4 strip across loop turns", VS, gs_with(
        "triangles", "layout(triangle_strip, max_vertices = 9) out;",
        "  int n = 0;\n  while (true) {\n    if (n >= 3) break;\n" +
        "".join(put(f"gl_in[{i}].gl_Position * float(n + 1)", "vec4(1.0)") for i in range(3)) + "    n++;\n  }\n"),
     "in=triangles out=triangle_strip max=9"),
    # Branches that only pick values between a triangle's vertices.
    ("v4 single triangles with branches", VS, gs_with(
        "triangles", "layout(triangle_strip, max_vertices = 6) out;",
        "  float pick = 0.0;\n" + "".join(
            "".join(f"  if (_WireThickness > {i}.0) {{\n    pick = 1.0;\n  }} else {{\n    pick = 2.0;\n  }}\n" +
                    put(f"gl_in[{i}].gl_Position * pick", "vec4(1.0)") for i in range(3)) + "  EndPrimitive();\n"
            for _ in range(2))), "in=triangles out=triangle_strip max=6 step=3"),
    # A vertex only some runs emit: strips differ in length.
    ("v4 conditional vertex", VS, gs_with(
        "triangles", "layout(triangle_strip, max_vertices = 6) out;",
        "".join(put(f"gl_in[{i}].gl_Position", "vec4(1.0)") for i in range(2)) + "  if (_WireThickness > 0.0) {\n" +
        put("gl_in[2].gl_Position", "vec4(1.0)") + "  }\n  EndPrimitive();\n"),
     "in=triangles out=triangle_strip max=6"),
    # Three streams: too wide for whole channels, carried by component.
    ("v4 packed corner streams", VS_PACKED, GS_PACKED,
     "in=triangles out=triangle_strip max=3 corner=normal+tangent+uv0 pack=normal:3:12+tangent:4:0+uv0:2:12"),
    ("v4 packed to the last float", VS_PACKED_FULL, GS_PACKED_FULL,
     "in=triangles out=triangle_strip max=3 corner=normal+tangent+uv0 pack=normal:3:12+tangent:4:12+uv0:2:12"),
    ("v4 primitive id", VS, GS_WIREFRAME.replace("  gl_Position = gl_in[0]", "  if ((gl_PrimitiveIDIn & 1) != 0) return;\n"
                                                 "  gl_Position = gl_in[0]", 1), "in=triangles out=triangle_strip max=3"),
]

# Loops V4 does not unroll: they stay, with an iteration ceiling.
V4_KEPT_LOOPS = {"v4 loop that changes its counter", "v4 early loop exit", "v4 loop over the unroll limit",
                 "v4 compiled loop", "v4 data-dependent loop", "v4 strip across loop turns"}

# What a corner-stream program must declare and read: corner 0 from the
# stream's own channel, corners 1 and 2 from UV3, UV2 (colour) and UV1,
# the tangents (UV0), as GeometryExpansion::CornerSlots assigns them.
V4_CORNER_LINES = {
    "v4 per-corner colour and UV": [
        "in vec4 in_COLOR0;", "in vec2 in_TEXCOORD0;", "in vec4 in_TEXCOORD3;", "in vec4 in_TEXCOORD2;",
        "in vec2 in_TEXCOORD1;", "in vec2 in_TANGENT0;",
        "vivify_corner_in_COLOR0 = in_COLOR0;",
        "vivify_corner_in_COLOR0 = (vivify_prepared ? in_TEXCOORD3 : in_COLOR0);",
        "vivify_corner_in_COLOR0 = (vivify_prepared ? in_TEXCOORD2 : in_COLOR0);",
        "vivify_corner_in_TEXCOORD0 = (vivify_prepared ? in_TEXCOORD1 : in_TEXCOORD0);",
        "vivify_corner_in_TEXCOORD0 = (vivify_prepared ? in_TANGENT0 : in_TEXCOORD0);",
    ],
}

V4_REFUSED = {
    "more than 16 vertices": GS_WIREFRAME.replace("max_vertices = 3", "max_vertices = 32"),
    "a loop with no way out": GS_WIREFRAME.replace("  return;\n}\n", "  while (true) {}\n  return;\n}\n"),
    "a do-while loop": GS_WIREFRAME.replace("  return;\n}\n", "  int k = 0;\n  do { k++; } while (k < 3);\n  return;\n}\n"),
    "a loop without braces": GS_WIREFRAME.replace("  return;\n}\n", "  int k = 0;\n  while (k < 3) k++;\n  return;\n}\n"),
    "no emission": GS_WIREFRAME.replace("EmitVertex();", "/* none */"),
    "adjacency input": GS_WIREFRAME.replace("layout(triangles) in;", "layout(triangles_adjacency) in;"),
}


def main():
    work = tempfile.mkdtemp(prefix="vivify-lower-")
    tool = os.path.join(work, "lower")
    subprocess.run([os.environ.get("CXX", "g++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-I", os.path.join(ROOT, "include"), "-o", tool,
                    os.path.join(HERE, "lower_main.cpp"), os.path.join(ROOT, "src", "VivifyGeometryLowering.cpp"),
                    os.path.join(ROOT, "src", "VivifyGeometryExpansion.cpp")],
                   check=True)

    def write(name, text):
        path = os.path.join(work, name)
        with open(path, "w") as f:
            f.write(text)
        return path

    vs = write("in.vert.txt", VS)
    frag = write("in.frag", FS)
    failures = 0
    for label, gs_text in (("wireframe", GS_WIREFRAME), ("exploding triangles", GS_EXPLODE), ("bounded loop", GS_LOOP)):
        gs = write(label.replace(" ", "_") + ".geom.txt", gs_text)
        run = subprocess.run([tool, vs, gs], capture_output=True, text=True)
        if run.returncode != 0:
            print(f"FAIL {label}: {run.stderr.strip()}")
            failures += 1
            continue
        lowered = write(label.replace(" ", "_") + ".vert", run.stdout)
        if "vivify:lowered-triangle-geometry" not in run.stdout or "gl_Layer" in run.stdout or \
                "gl_InvocationID" in run.stdout:
            print(f"FAIL {label}: lowered source is missing the marker or kept geometry-only builtins")
            failures += 1
            continue
        check = glslang(lowered, frag)
        if check is not None and check.returncode != 0:
            print(f"FAIL {label}: glslangValidator\n{check.stdout}{check.stderr}")
            failures += 1
            continue
        print(f"ok   {label}: lowered" + (", compiles and links" if check else " (not compiled)"))
    for label, gs_text in REFUSED.items():
        gs = write("refuse.geom.txt", gs_text)
        run = subprocess.run([tool, vs, gs], capture_output=True, text=True)
        if run.returncode == 0:
            print(f"FAIL refuse {label}: was lowered")
            failures += 1
        else:
            print(f"ok   refuses {label}: {run.stderr.strip()}")
    # A stage that only draws in orthographic cameras (AreaLit's light
    # meshes): its opening check moves into the flattened vertex program.
    gs_gated = GS_HEAD.replace("uniform float _WireThickness;",
                               "uniform float _WireThickness;\nuniform vec4 unity_OrthoParams;") + """void main() {
  ivec4 r0, r1;
  int vivify_EyeCopy = VIVIFY_EYE_COPY != 0 ? gl_InvocationID : 0;
  r0.x = (unity_OrthoParams.w != 1.0) ? -1 : 0;
  if (r0.x != 0) {
    return;
  }
""" + emit(0, "1.0, 0.0, 0.0") + emit(1, "0.0, 1.0, 0.0") + emit(2, "0.0, 0.0, 1.0") + "  return;\n}\n"
    gs = write("gated.geom.txt", gs_gated)
    run = subprocess.run([tool, "--gate", vs, gs], capture_output=True, text=True)
    plain_fs = write("gated.frag", FS.replace("in vec4 gs_TEXCOORD1;\nin vec4 vs_TEXCOORD2;\n", "in vec4 vs_TEXCOORD1;\n")
                     .replace("min(min(gs_TEXCOORD1.x, gs_TEXCOORD1.y), gs_TEXCOORD1.z) * gs_TEXCOORD1.w) + vs_TEXCOORD2 * 0.0",
                              "vs_TEXCOORD1.x)"))
    if run.returncode != 0 or "if (unity_OrthoParams.w != 1.0) gl_Position = vec4(0.0);" not in run.stdout \
            or run.stdout.count("uniform vec4 unity_OrthoParams;") != 1:
        print(f"FAIL gate: {run.stderr.strip()}\n{run.stdout}")
        failures += 1
    else:
        gated = write("gated.vert", run.stdout)
        check = glslang(gated, plain_fs)
        if check is not None and check.returncode != 0:
            print(f"FAIL gate: glslangValidator\n{check.stdout}{check.stderr}")
            failures += 1
        else:
            print("ok   gate: the orthographic-camera check is kept and compiles")
    # A check that reads a varying is not a camera check: no gate.
    gs = write("ungated.geom.txt", gs_gated.replace("(unity_OrthoParams.w != 1.0)", "(vs_TEXCOORD1[0].w != 1.0)"))
    run = subprocess.run([tool, "--gate", vs, gs], capture_output=True, text=True)
    if run.returncode == 0:
        print("FAIL gate: a varying-based check was taken as a gate")
        failures += 1
    else:
        print("ok   no gate for a varying-based check")
    failures += check_v4(tool, write, frag)
    if not GLSLANG:
        print("note: glslangValidator not installed; lowered programs were not compiled")
    return 1 if failures else 0


def build_gl_compare(work):
    """The gl_compare tool, or None where it cannot be built."""
    out = os.path.join(work, "gl_compare")
    run = subprocess.run([os.environ.get("CXX", "g++"), "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                          "-I", os.path.join(ROOT, "include"), "-o", out, os.path.join(HERE, "gl_compare.cpp"),
                          os.path.join(ROOT, "src", "VivifyGeometryExpansion.cpp"), "-lEGL", "-lGLESv2"],
                         capture_output=True, text=True)
    if run.returncode != 0 and os.environ.get("VIVIFY_REQUIRE_GL"):
        print(run.stderr)
    return out if run.returncode == 0 else None


# Reads corners a triangle does not have, or emits past max_vertices:
# undefined in the original, so there is nothing to compare with.
V4_NOT_DRAWN = {"v4 loop over the unroll limit"}


def check_v4(tool, write, frag):
    failures = 0
    gl = build_gl_compare(os.path.dirname(tool))
    drawn = 0
    for label, vs_text, gs_text, signature in V4_CASES:
        vs = write("v4.vert.txt", vs_text)
        gs = write("v4.geom.txt", gs_text)
        run = subprocess.run([tool, "--v4", vs, gs], capture_output=True, text=True)
        if run.returncode != 0:
            print(f"FAIL {label}: {run.stderr.strip()}")
            failures += 1
            continue
        out = run.stdout
        problems = []
        if f"// vivify:lowered-geometry-v4 {signature}\n" not in out:
            problems.append("marker or signature " + run.stderr.strip())
        for word in ("gl_Layer", "gl_InvocationID", "EmitVertex", "EndPrimitive", "gl_in", "VIVIFY_EYE_COPY",
                     "vivify_EyeCopy", "#ifdef", "layout(triangle", "layout(points", "layout(line"):
            if word in out:
                problems.append("kept " + word)
        if label not in V4_KEPT_LOOPS and ("for (int i = 0; i < 3" in out or "for (int j" in out):
            problems.append("kept a source loop")
        if out.count("void main()") != 1 or "in vec4 in_TEXCOORD4;" not in out:
            problems.append("program shape")
        if "points" not in signature.split()[0] and "in vec4 in_TEXCOORD5;" not in out:
            problems.append("no corner channel")
        if "out=points" in signature and "gl_PointSize = 1.0;" not in out:
            problems.append("no point size")
        if (label in V4_KEPT_LOOPS) != ("if (++vivify_loops > 4096) break;" in out):
            problems.append("loop ceiling")
        for line in V4_CORNER_LINES.get(label, []):
            if line not in out:
                problems.append("missing " + line)
        if label in V4_CORNER_LINES and ("world * in_COLOR0" in out or "vec4(in_TEXCOORD0," in out):
            problems.append("a corner stream read directly")
        if problems:
            print(f"FAIL {label}: " + ", ".join(problems))
            failures += 1
            continue
        lowered = write(label.replace(" ", "_") + ".vert", out)
        check = glslang(lowered, frag)
        if check is not None and check.returncode != 0:
            print(f"FAIL {label}: glslangValidator\n{check.stdout}{check.stderr}")
            failures += 1
            continue
        note = "" if check else " (not compiled)"
        if gl and label not in V4_NOT_DRAWN:
            same = subprocess.run([gl, vs, gs, lowered], capture_output=True, text=True, timeout=60)
            if same.returncode == 77:
                gl = None
            elif same.returncode != 0 or same.stdout.startswith("0 "):
                print(f"FAIL {label}: does not draw what the geometry stage draws: {same.stdout}{same.stderr}")
                failures += 1
                continue
            else:
                drawn += 1
                note += "; " + same.stdout.strip()
        print(f"ok   {label}: {run.stderr.strip()}" + note)
    if not drawn:
        print("note: no GLES 3.2 driver; the V4 programs were not compared with their geometry stages")
        if os.environ.get("VIVIFY_REQUIRE_GL"):
            failures += 1
    # A shader's variants share one expanded mesh: each must draw the same from
    # a layout wider than its own needs.
    shared = "in=triangles out=triangle_strip max=8 corner=normal+tangent+uv0 pack=normal:3:12+tangent:4:12+uv0:2:12"
    for label, vs_text, gs_text in (("no streams", VS, GS_EXPLODE), ("a loop", VS, GS_COMPILED_LOOP),
                                    ("part of the streams", VS_PACKED, GS_PACKED),
                                    ("all of the streams", VS_PACKED_FULL, GS_PACKED_FULL)):
        vs = write("v4.vert.txt", vs_text)
        gs = write("v4.geom.txt", gs_text)
        run = subprocess.run([tool, "--v4", vs, gs, shared], capture_output=True, text=True)
        problem = run.stderr.strip() if run.returncode or f"-v4 {shared}\n" not in run.stdout else ""
        note = ""
        if gl and not problem:
            same = subprocess.run([gl, vs, gs, write("shared.vert", run.stdout)], capture_output=True, text=True, timeout=60)
            problem = "" if same.returncode == 0 and not same.stdout.startswith("0 ") else same.stdout + same.stderr
            note = "; " + same.stdout.strip()
        print(f"FAIL v4 shared layout, {label}: {problem}" if problem else f"ok   v4 shared layout, {label}{note}")
        failures += bool(problem)
    for label, gs_text in V4_REFUSED.items():
        vs = write("v4.vert.txt", VS)
        gs = write("v4.refuse.geom.txt", gs_text)
        run = subprocess.run([tool, "--v4", vs, gs], capture_output=True, text=True)
        if run.returncode == 0:
            print(f"FAIL v4 refuse {label}: was lowered")
            failures += 1
        else:
            print(f"ok   v4 refuses {label}: {run.stderr.strip()}")
    # Triangles in: per-corner streams are limited by the free channels, and
    # streams outside position, normal, tangent, colour and UV0-UV3 are refused.
    refused_vs = {
        "more corner streams than free channels": VS_CROWDED,
        "a corner stream outside the carried set": VS.replace("in vec4 in_POSITION0;\n",
                                                              "in vec4 in_POSITION0;\nin vec4 in_BLENDWEIGHTS0;\n").replace(
            "vs_TEXCOORD1 = world;", "vs_TEXCOORD1 = world * in_BLENDWEIGHTS0.x;"),
    }
    for label, vs_text in refused_vs.items():
        vs = write("v4.vert.txt", vs_text)
        gs = write("v4.geom.txt", GS_WIREFRAME)
        run = subprocess.run([tool, "--v4", vs, gs], capture_output=True, text=True)
        if run.returncode == 0:
            print(f"FAIL v4 refuse {label}: was lowered")
            failures += 1
        else:
            print(f"ok   v4 refuses {label}: {run.stderr.strip()}")
    return failures


if __name__ == "__main__":
    sys.exit(main())

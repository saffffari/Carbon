#version 450

layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 params;
    mat4 preview;
} pc;

void main() {
    frag_color = pc.color;
}

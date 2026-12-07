#version 450

layout(location = 0) in vec3 position;
layout(location = 0) out vec3 vertexColor;

layout(set = 0, binding = 0, std140) uniform Object {
    mat4 mvp;
    vec4 tint;
} object;

void main() {
    gl_Position = object.mvp * vec4(position, 1.0);
    vec3 localColor = vec3(0.55) + 0.45 * position;
    vertexColor = localColor * object.tint.rgb;
}

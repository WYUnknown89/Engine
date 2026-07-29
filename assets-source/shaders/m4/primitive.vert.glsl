#version 450

layout(set = 0, binding = 0) uniform Camera {
    mat4 view_projection;
} camera;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;

layout(location = 0) out vec3 fragment_colour;
layout(location = 1) out vec2 fragment_uv;

void main() {
    gl_Position = camera.view_projection * vec4(in_position, 1.0);
    fragment_colour = abs(normalize(in_normal));
    fragment_uv = in_uv;
}

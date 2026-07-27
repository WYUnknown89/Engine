#version 450

layout(set = 0, binding = 0) uniform Camera {
    mat4 view_projection;
} camera;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_colour;

layout(location = 0) out vec3 fragment_colour;

void main() {
    gl_Position = camera.view_projection * vec4(in_position, 1.0);
    fragment_colour = in_colour;
}

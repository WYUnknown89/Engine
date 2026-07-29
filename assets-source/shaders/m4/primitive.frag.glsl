#version 450

layout(location = 0) in vec3 fragment_colour;
layout(location = 1) in vec2 fragment_uv;

layout(set = 0, binding = 1) uniform sampler2D albedo_texture;

layout(location = 0) out vec4 out_colour;

void main() {
    out_colour = texture(albedo_texture, fragment_uv) * vec4(fragment_colour, 1.0);
}

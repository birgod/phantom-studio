#version 440

layout(location = 0) in vec2 position_attr;
layout(location = 1) in vec2 texcoord_attr;
layout(location = 0) out vec2 v_texc;

void main() {
    gl_Position = vec4(position_attr, 0.0, 1.0);
    v_texc = texcoord_attr;
}

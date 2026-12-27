/* Navi5 host app — the console's GPU runtime (evo_agc_*) on OpenGL 4.1.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * app/src/gfx/gfx_agc.cpp runs unmodified on top of this. "GPU addresses" are
 * offsets into a per-frame arena, descriptors carry a texture's address and size
 * in our own layout, and a draw is executed at once instead of being recorded.
 * The glass shader is the app's own (app/shaders/liquid_glass.pipe), read at
 * start. The UI and blur shaders exist in the repository only as PS5 bytecode,
 * so those two are rewritten here from the constants gfx_agc.cpp passes.
 */
#define GL_SILENCE_DEPRECATION
#include "host.h"
#include <OpenGL/gl3.h>
#include <png.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <vector>

extern "C" {
#include "evo_agc_runtime.h"
#include "evo_agc_writer.h"
}

namespace {
constexpr uint64_t kArenaBase = 0x10000;             /* arena "GPU" addresses start here */
constexpr size_t kArenaBytes = 64u << 20;
constexpr uint64_t kSurface = 0xfeed000000000000ull; /* + index: 0 scanout, 1.. layers */
enum { kKindUpload = 1, kKindSurface = 2 };

SDL_Window *window;
SDL_GLContext context;
uint8_t *arena;
size_t arena_used;
SceAgcCommandBuffer command_buffer;
evo_agc_transient_ring_t ring;

struct Surface { GLuint texture, framebuffer; };
Surface surfaces[1 + EVO_AGC_MAX_LAYERS];
evo_agc_layer_surface_t layers[EVO_AGC_MAX_LAYERS];
GLuint programs[EVO_AGC_PIPE_COUNT], vao_ui, vao_empty, vbo, ibo, ubo;
int pipeline, blend = -1;
uint32_t vs_user[16], ps_user[16];
uint64_t frame;

struct Upload { GLuint texture = 0; int w = 0, h = 0; bool dirty = true; uint64_t used = 0; };
std::unordered_map<uint64_t, Upload> uploads;

void *cpu(uint64_t gpu) { return arena + (gpu - kArenaBase); }

GLuint compile(GLenum type, const std::string &source, const char *name)
{
    const GLuint s = glCreateShader(type);
    const char *text = source.c_str();
    glShaderSource(s, 1, &text, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        std::fprintf(stderr, "host: %s shader:\n%s\n", name, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint link(const std::string &vs, const std::string &fs, const char *name)
{
    const GLuint v = compile(GL_VERTEX_SHADER, vs, name), f = compile(GL_FRAGMENT_SHADER, fs, name);
    if (!v || !f) return 0;
    const GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        std::fprintf(stderr, "host: %s program:\n%s\n", name, log);
        return 0;
    }
    return p;
}

/* Row 0 of every surface is the top of the picture, as on the console, so clip-space
 * y is flipped here and once more when the frame goes to the window. */
const char *kUiVs = R"(#version 410 core
layout(location = 0) in vec2 pos; layout(location = 1) in vec4 rgba; layout(location = 2) in vec2 uv;
layout(std140) uniform C { mat4 m; vec4 pad; vec4 box; vec4 flags; vec4 radii; };
out vec4 color; out vec2 at; out vec2 px;
void main() { gl_Position = m * vec4(pos, 0.0, 1.0); gl_Position.y = -gl_Position.y; color = rgba; at = uv; px = pos; }
)";
const char *kUiFs = R"(#version 410 core
layout(std140) uniform C { mat4 m; vec4 pad; vec4 box; vec4 flags; vec4 radii; };
uniform sampler2D source; in vec4 color; in vec2 at; in vec2 px; out vec4 result;
void main() {
    float cover = 1.0;
    if (flags.y > 0.5) {
        vec2 half_size = 0.5 * (box.zw - box.xy);
        float r = min(radii.x, min(half_size.x, half_size.y));
        vec2 q = abs(px - 0.5 * (box.xy + box.zw)) - (half_size - vec2(r));
        cover = clamp(0.5 - (length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r), 0.0, 1.0);
    }
    result = texture(source, at) * color * cover;
}
)";
const char *kQuadVs = R"(#version 410 core
out vec2 at;
void main() { vec2 p = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1)); at = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }
)";
const char *kBlurFs = R"(#version 410 core
layout(std140) uniform C { vec4 params; vec4 offsets[16]; vec4 weights[16]; };
uniform sampler2D source; in vec2 at; out vec4 result;
void main() {
    vec4 sum = texture(source, at) * weights[0].x;
    for (int i = 1; i <= int(params.z); ++i)
        sum += (texture(source, at + offsets[i].xy) + texture(source, at - offsets[i].xy)) * weights[i].x;
    result = vec4(sum.rgb, 1.0);
}
)";

std::string section(const std::string &pipe, const std::string &name)
{
    const size_t head = pipe.find("\n[" + name + "]\n");
    if (head == std::string::npos) return {};
    const size_t from = head + name.size() + 4;
    size_t end = from;
    /* The next "[Section]" line; GLSL has no line that starts with a bracket. */
    while ((end = pipe.find('\n', end)) != std::string::npos && pipe[end + 1] != '[') ++end;
    return pipe.substr(from, end - from);
}
void replace(std::string &s, const std::string &from, const std::string &to)
{
    for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
}
/* Vulkan GLSL to desktop GL 4.1: names and binding qualifiers only. */
std::string to_gl(std::string s)
{
    replace(s, "#version 450", "#version 410 core");
    replace(s, "gl_VertexIndex", "gl_VertexID");
    replace(s, "layout(set = 0, binding = 0, std140)", "layout(std140)");
    replace(s, "layout(set = 1, binding = 0) ", "");
    replace(s, "gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);",
            "gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); gl_Position.y = -gl_Position.y;");
    return s;
}

void target(int index)
{
    glBindFramebuffer(GL_FRAMEBUFFER, surfaces[index].framebuffer);
    glViewport(0, 0, host::options.width, host::options.height);
}

void bind_texture(const uint32_t *t)
{
    uint64_t address;
    std::memcpy(&address, t, 8);
    glActiveTexture(GL_TEXTURE0);
    if (t[5] == kKindSurface) {
        glBindTexture(GL_TEXTURE_2D, surfaces[address - kSurface].texture);
        return;
    }
    Upload &u = uploads[address];
    const int w = int(t[2] & 0xffff), h = int(t[2] >> 16);
    if (!u.texture) glGenTextures(1, &u.texture);
    glBindTexture(GL_TEXTURE_2D, u.texture);
    if (u.dirty || u.w != w || u.h != h) {
        glPixelStorei(GL_UNPACK_ROW_LENGTH, GLint(t[4] / 4));
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, reinterpret_cast<void *>(address));
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        u.w = w; u.h = h; u.dirty = false;
    }
    const GLint filter = t[8] ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    u.used = frame;
}

void draw(uint32_t count, const uint16_t *gpu_indices)
{
    if (!programs[pipeline]) return;
    glUseProgram(programs[pipeline]);
    const bool ui = pipeline == EVO_AGC_PIPE_UI;
    const uint32_t *constants = static_cast<uint32_t *>(cpu(ui ? vs_user[0] : ps_user[0]));
    uint64_t address;
    std::memcpy(&address, constants, 8);
    glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    glBufferData(GL_UNIFORM_BUFFER, constants[2], cpu(address), GL_STREAM_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);
    bind_texture(static_cast<uint32_t *>(cpu(ps_user[1])));
    glBindVertexArray(ui ? vao_ui : vao_empty);
    if (ui) {
        const uint32_t *v = static_cast<uint32_t *>(cpu(vs_user[1]));
        std::memcpy(&address, v, 8);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v[2]) * v[3], cpu(address), GL_STREAM_DRAW);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, count * 2, cpu(reinterpret_cast<uint64_t>(gpu_indices)), GL_STREAM_DRAW);
    glDrawElements(GL_TRIANGLES, GLsizei(count), GL_UNSIGNED_SHORT, nullptr);
}

/* Largest rectangle of the canvas's shape in the window, centred. */
void show()
{
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    const float k = std::min(float(w) / host::options.width, float(h) / host::options.height);
    const int vw = int(host::options.width * k), vh = int(host::options.height * k), x = (w - vw) / 2, y = (h - vh) / 2;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, surfaces[0].framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBlitFramebuffer(0, 0, host::options.width, host::options.height, x, y + vh, x + vw, y, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glEnable(GL_SCISSOR_TEST);
    SDL_GL_SwapWindow(window);
}
} // namespace

namespace host {
void toggle_fullscreen()
{
    SDL_SetWindowFullscreen(window, !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
}
bool capture(const std::string &path)
{
    std::vector<uint8_t> pixels(size_t(options.width) * options.height * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, surfaces[0].framebuffer);
    glReadPixels(0, 0, options.width, options.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = png_uint_32(options.width);
    image.height = png_uint_32(options.height);
    image.format = PNG_FORMAT_RGBA;
    return png_image_write_to_file(&image, path.c_str(), 0, pixels.data(), 0, nullptr) != 0;
}
}

extern "C" {
int evo_agc_runtime_init(int, int, int)
{
    const int cw = host::options.width, ch = host::options.height;
    /* Without focus SDL drops pad input, releases included: a held stick would stick. */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | (host::options.headless ? 0 : SDL_INIT_GAMEPAD))) host::fail("SDL_Init");
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    window = SDL_CreateWindow("Navi5 host", 1280, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
        SDL_WINDOW_HIGH_PIXEL_DENSITY | (host::options.headless ? SDL_WINDOW_HIDDEN : 0));
    if (!window || !(context = SDL_GL_CreateContext(window))) host::fail("OpenGL window");
    SDL_GL_SetSwapInterval(host::options.headless ? 0 : 1); /* pump_events holds 60 fps */

    for (Surface &s : surfaces) {
        glGenTextures(1, &s.texture);
        glBindTexture(GL_TEXTURE_2D, s.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cw, ch, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &s.framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, s.framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.texture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) host::fail("framebuffer");
    }
    for (int i = 0; i < EVO_AGC_MAX_LAYERS; ++i) {
        layers[i] = {};
        layers[i].width = uint32_t(cw);
        layers[i].height = uint32_t(ch);
        layers[i].gpu_addr = kSurface + 1 + uint64_t(i);
        layers[i].pool_index = i;
    }
    programs[EVO_AGC_PIPE_UI] = link(kUiVs, kUiFs, "ui");
    programs[EVO_AGC_PIPE_UI_BLUR] = link(kQuadVs, kBlurFs, "blur");
    if (!programs[EVO_AGC_PIPE_UI] || !programs[EVO_AGC_PIPE_UI_BLUR]) host::fail("shaders");
    std::ifstream file(NAVI5_HOST_APP_DIR "/shaders/liquid_glass.pipe");
    std::stringstream text;
    text << file.rdbuf();
    programs[EVO_AGC_PIPE_UI_GLASS] = link(to_gl(section(text.str(), "VsGlsl")), to_gl(section(text.str(), "FsGlsl")), "glass");
    if (!programs[EVO_AGC_PIPE_UI_GLASS]) std::fprintf(stderr, "host: no glass shader; the app falls back to plain blur\n");

    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ibo);
    glGenBuffers(1, &ubo);
    glGenVertexArrays(1, &vao_empty);
    glGenVertexArrays(1, &vao_ui);
    glBindVertexArray(vao_ui);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 20, nullptr);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 20, reinterpret_cast<void *>(8));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void *>(12));
    for (GLuint i = 0; i < 3; ++i) glEnableVertexAttribArray(i);
    glEnable(GL_SCISSOR_TEST);
    arena = static_cast<uint8_t *>(std::malloc(kArenaBytes));
    return arena ? 0 : -1;
}

void evo_agc_runtime_frame_begin(void)
{
    ++frame;
    arena_used = 0;
    target(0);
}
void evo_agc_runtime_clear_black(void)
{
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
}
void evo_agc_runtime_present(void)
{
    host::draw_keyboard();
    show();
    static uint64_t since = SDL_GetTicks(), shown = 0;
    ++shown;
    if (const uint64_t ms = SDL_GetTicks() - since; ms >= 1000) {
        host::fps = double(shown) * 1000 / double(ms);
        SDL_SetWindowTitle(window, ("Navi5 host - " + std::to_string(int(host::fps + .5)) + " fps").c_str());
        since += ms;
        shown = 0;
    }
    /* Freed pool blocks leave their copies here; drop what no frame used lately. */
    if (frame % 300 == 0)
        for (auto it = uploads.begin(); it != uploads.end();) {
            if (it->second.used + 300 >= frame) { ++it; continue; }
            glDeleteTextures(1, &it->second.texture);
            it = uploads.erase(it);
        }
    host::pump_events();
}
void evo_agc_runtime_get_size(int *w, int *h) { *w = host::options.width; *h = host::options.height; }
SceAgcCommandBuffer *evo_agc_runtime_get_current_cb(void) { return &command_buffer; }
evo_agc_transient_ring_t *evo_agc_runtime_get_transient_ring(void) { return &ring; }
uint32_t evo_agc_runtime_get_current_slot(void) { return 0; }
int evo_agc_runtime_hdr_output_active(void) { return 0; }
int evo_agc_runtime_is_120hz(void) { return 0; }
void evo_agc_runtime_note_draw(void) {}
void evo_agc_runtime_note_drop(int kind) { std::fprintf(stderr, "host: draw dropped (kind %d)\n", kind); }
int evo_agc_runtime_pipeline_valid(int id) { return programs[id] != 0; }
uint64_t evo_agc_runtime_get_pipe_draw_modifier(int) { return 0; }
evo_agc_user_data_layout_t evo_agc_runtime_get_user_data_layout(int) { return {2, 2, 0, 1, 0, 1}; }
void evo_agc_runtime_bind_pipeline(int id) { pipeline = id; }
void evo_agc_runtime_set_scissor(int x, int y, int w, int h) { glScissor(x, y, std::max(0, w), std::max(0, h)); }
void evo_agc_runtime_set_blend(int mode)
{
    if (mode == blend) return;
    blend = mode;
    if (mode == EVO_AGC_BLEND_NONE) { glDisable(GL_BLEND); return; }
    glEnable(GL_BLEND);
    glBlendFunc(mode == EVO_AGC_BLEND_ALPHA ? GL_SRC_ALPHA : GL_ONE,
                mode == EVO_AGC_BLEND_ADDITIVE ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
}
/* The app flushes a texture once after writing it: that is when our copy goes stale. */
void evo_agc_runtime_cache_flush(const void *address, size_t)
{
    const auto it = uploads.find(reinterpret_cast<uint64_t>(address));
    if (it != uploads.end()) it->second.dirty = true;
}

int evo_agc_has_layers(void) { return 1; }
void evo_agc_layers_set_clear(int) {}
int evo_agc_layer_acquire(evo_agc_layer_surface_t **out)
{
    *out = nullptr;
    for (auto &layer : layers)
        if (!layer.in_use) { layer.in_use = 1; *out = &layer; return 0; }
    return -1;
}
void evo_agc_layer_release(evo_agc_layer_surface_t *layer) { if (layer) layer->in_use = 0; }
int evo_agc_set_layer_target(const evo_agc_layer_surface_t *layer) { target(layer ? 1 + layer->pool_index : 0); return 0; }
void evo_agc_get_scanout_layer(evo_agc_layer_surface_t *out)
{
    *out = {};
    out->width = uint32_t(host::options.width);
    out->height = uint32_t(host::options.height);
    out->gpu_addr = kSurface;
}
void evo_agc_flush_color_target(void) {}

int evo_agc_transient_ring_alloc(evo_agc_transient_ring_t *, uint32_t, size_t bytes, size_t alignment,
                                 evo_agc_transient_slice_t *slice)
{
    const size_t at = (arena_used + alignment - 1) & ~(alignment - 1);
    if (at + bytes > kArenaBytes) return EVO_AGC_TRANSIENT_EXHAUSTED;
    arena_used = at + bytes;
    *slice = {arena + at, kArenaBase + at, at, bytes};
    return EVO_AGC_TRANSIENT_OK;
}

/* Descriptors, our own layout: [0,1] address, [2] and [3] sizes, [4] pitch, [5] kind.
 * gfx_agc.cpp swaps channels of a surface through [3], which textures leave unused. */
int evo_agc_build_vsharp(uint32_t *out, uint64_t address, uint32_t stride, uint32_t records)
{
    std::memcpy(out, &address, 8);
    out[2] = stride;
    out[3] = records;
    return 0;
}
int evo_agc_build_constant_vsharp(uint32_t *out, uint64_t address, uint32_t bytes)
{
    return evo_agc_build_vsharp(out, address, bytes, 1);
}
int evo_agc_build_tsharp_rgba8(uint32_t *out, uint64_t address, uint32_t w, uint32_t h, uint32_t pitch)
{
    std::memset(out, 0, 32);
    std::memcpy(out, &address, 8);
    out[2] = w | (h << 16);
    out[4] = pitch;
    out[5] = kKindUpload;
    return 0;
}
int evo_agc_build_tsharp_render_target(uint32_t *out, uint64_t address, uint32_t w, uint32_t h, int)
{
    evo_agc_build_tsharp_rgba8(out, address, w, h, 0);
    out[5] = kKindSurface;
    return 0;
}
int evo_agc_build_tsharp_render_target_10bit(uint32_t *out, uint64_t address, uint32_t w, uint32_t h)
{
    return evo_agc_build_tsharp_render_target(out, address, w, h, 0);
}
int evo_agc_build_ssharp(uint32_t *out, int, int bilinear) { std::memset(out, 0, 16); out[0] = uint32_t(bilinear); return 0; }
int evo_agc_writer_set_user_data_gs(SceAgcCommandBuffer *, const uint32_t *v, uint32_t n) { std::memcpy(vs_user, v, n * 4); return 0; }
int evo_agc_writer_set_user_data_ps(SceAgcCommandBuffer *, const uint32_t *v, uint32_t n) { std::memcpy(ps_user, v, n * 4); return 0; }
int evo_agc_writer_draw_index(SceAgcCommandBuffer *, uint32_t n, const uint16_t *indices) { draw(n, indices); return 0; }
int evo_agc_writer_draw_index_modifier(SceAgcCommandBuffer *, uint32_t n, const uint16_t *indices, uint64_t) { draw(n, indices); return 0; }
int evo_agc_writer_wait_idle(SceAgcCommandBuffer *, uint64_t, volatile uint32_t *, uint32_t) { return 0; }
}

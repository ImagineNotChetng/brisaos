#include "gbm_output.hpp"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace comp {

namespace {

constexpr uint32_t FOURCC_XRGB8888 = 0x34325258u; /* 'XR24' */
constexpr uint32_t FOURCC_ARGB8888 = 0x34325241u; /* 'AR24' */
constexpr uint64_t MOD_INVALID = 0x00ffffffffffffffULL;

/* EGL extension tokens that may not be enabled without EGL_EGLEXT_PROTOTYPES. */
constexpr EGLenum KHR_PLATFORM_GBM = 0x31D7;
constexpr EGLenum EXT_LINUX_DMA_BUF = 0x3270;
constexpr EGLint EXT_DMA_BUF_FOURCC = 0x3271;
constexpr EGLint EXT_DMA_BUF_P0_FD = 0x3272;
constexpr EGLint EXT_DMA_BUF_P0_OFF = 0x3273;
constexpr EGLint EXT_DMA_BUF_P0_PITCH = 0x3274;
constexpr EGLint EXT_DMA_BUF_P1_FD = 0x3275;
constexpr EGLint EXT_DMA_BUF_P1_OFF = 0x3276;
constexpr EGLint EXT_DMA_BUF_P1_PITCH = 0x3277;
constexpr EGLint EXT_DMA_BUF_P2_FD = 0x3278;
constexpr EGLint EXT_DMA_BUF_P2_OFF = 0x3279;
constexpr EGLint EXT_DMA_BUF_P2_PITCH = 0x327A;
constexpr EGLint EXT_DMA_BUF_P3_FD = 0x3440;
constexpr EGLint EXT_DMA_BUF_P3_OFF = 0x3441;
constexpr EGLint EXT_DMA_BUF_P3_PITCH = 0x3442;
constexpr EGLint EXT_DMA_BUF_P0_MOD_LO = 0x3443;
constexpr EGLint EXT_DMA_BUF_P0_MOD_HI = 0x3444;
constexpr EGLint EXT_DMA_BUF_P1_MOD_LO = 0x3445;
constexpr EGLint EXT_DMA_BUF_P1_MOD_HI = 0x3446;
constexpr EGLint EXT_DMA_BUF_P2_MOD_LO = 0x3447;
constexpr EGLint EXT_DMA_BUF_P2_MOD_HI = 0x3448;
constexpr EGLint EXT_DMA_BUF_P3_MOD_LO = 0x3449;
constexpr EGLint EXT_DMA_BUF_P3_MOD_HI = 0x344A;

template <typename Fn> bool load_sym(void *lib, const char *name, Fn *out) {
    if (!lib || !name || !out) {
        return false;
    }
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    memcpy(out, &sym, sizeof(*out));
    return true;
}

template <typename Fn> void load_egl_ext(const MesaApi &mesa, const char *name, Fn *out) {
    *out = nullptr;
    if (!mesa.egl_get_proc_address) {
        return;
    }
    void (*sym)(void) = mesa.egl_get_proc_address(name);
    if (sym) {
        memcpy(out, &sym, sizeof(*out));
    }
}

void *open_lib(const char *lib_dir, const char *soname) {
    if (lib_dir && lib_dir[0] != '\0') {
        char path[512];
        int n = snprintf(path, sizeof(path), "%s/%s", lib_dir, soname);
        if (n > 0 && static_cast<size_t>(n) < sizeof(path)) {
            return dlopen(path, RTLD_NOW | RTLD_LOCAL);
        }
        return nullptr;
    }
    return dlopen(soname, RTLD_NOW | RTLD_LOCAL);
}

bool str_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p != '\0'; p++) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0') {
            char a = p[i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
            if (a != b) break;
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

bool has_extension(const char *exts, const char *name) {
    if (!exts || !name || !name[0]) {
        return false;
    }
    size_t nlen = strlen(name);
    const char *p = exts;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *end = p;
        while (*end && *end != ' ') end++;
        if (static_cast<size_t>(end - p) == nlen && memcmp(p, name, nlen) == 0) {
            return true;
        }
        p = end;
    }
    return false;
}

uint32_t premultiply_argb(uint32_t px) {
    uint32_t a = (px >> 24) & 0xffu;
    if (a == 0u) return 0u;
    if (a == 255u) return px;
    uint32_t r = (((px >> 16) & 0xffu) * a + 127u) / 255u;
    uint32_t g = (((px >> 8) & 0xffu) * a + 127u) / 255u;
    uint32_t b = ((px & 0xffu) * a + 127u) / 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

struct GbmFbData {
    int drm_fd;
    uint32_t fb_id;
    int (*drm_mode_rm_fb)(int fd, uint32_t buffer_id);
};

void destroy_gbm_fb(struct gbm_bo *bo, void *data) {
    (void)bo;
    auto *fb = static_cast<GbmFbData *>(data);
    if (!fb) {
        return;
    }
    if (fb->drm_fd >= 0 && fb->fb_id != 0 && fb->drm_mode_rm_fb) {
        fb->drm_mode_rm_fb(fb->drm_fd, fb->fb_id);
    }
    free(fb);
}

const char *SOLID_VERT_SRC =
    "attribute vec2 a_pos;\n"
    "uniform vec2 u_screen;\n"
    "void main() {\n"
    "    vec2 ndc = vec2((a_pos.x / u_screen.x) * 2.0 - 1.0,\n"
    "                    1.0 - (a_pos.y / u_screen.y) * 2.0);\n"
    "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "}\n";

const char *SOLID_FRAG_SRC =
    "precision mediump float;\n"
    "uniform vec4 u_color;\n"
    "void main() {\n"
    "    gl_FragColor = u_color;\n"
    "}\n";

const char *TEX_VERT_SRC =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "uniform vec2 u_screen;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 ndc = vec2((a_pos.x / u_screen.x) * 2.0 - 1.0,\n"
    "                    1.0 - (a_pos.y / u_screen.y) * 2.0);\n"
    "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "}\n";

const char *TEX_FRAG_SRC =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_uv_min;\n"
    "uniform vec2 u_uv_max;\n"
    "uniform float u_swap_rb;\n"
    "uniform float u_force_opaque;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 uv = clamp(v_uv, u_uv_min, u_uv_max);\n"
    "    vec4 s = texture2D(u_tex, uv);\n"
    "    vec4 c = (u_swap_rb > 0.5) ? s.bgra : s;\n"
    "    if (u_force_opaque > 0.5) {\n"
    "        c.a = 1.0;\n"
    "    }\n"
    "    gl_FragColor = c;\n"
    "}\n";

GLuint compile_shader(const GlDispatch *gl, GLenum type, const char *src) {
    GLuint sh = gl->create_shader(type);
    if (!sh) {
        return 0;
    }
    gl->shader_source(sh, 1, &src, nullptr);
    gl->compile_shader(sh);
    GLint ok = 0;
    gl->get_shaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        gl->delete_shader(sh);
        return 0;
    }
    return sh;
}

GLuint link_program(const GlDispatch *gl, const char *vs_src, const char *fs_src) {
    GLuint vs = compile_shader(gl, GL_VERTEX_SHADER, vs_src);
    if (!vs) {
        return 0;
    }
    GLuint fs = compile_shader(gl, GL_FRAGMENT_SHADER, fs_src);
    if (!fs) {
        gl->delete_shader(vs);
        return 0;
    }
    GLuint prog = gl->create_program();
    if (!prog) {
        gl->delete_shader(vs);
        gl->delete_shader(fs);
        return 0;
    }
    gl->attach_shader(prog, vs);
    gl->attach_shader(prog, fs);
    gl->link_program(prog);
    gl->delete_shader(vs);
    gl->delete_shader(fs);
    GLint ok = 0;
    gl->get_programiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        gl->delete_program(prog);
        return 0;
    }
    return prog;
}

} // namespace

MesaApi::MesaApi() {
    memset(this, 0, sizeof(*this));
}

MesaApi::~MesaApi() {
    unload();
}

bool MesaApi::load(const char *lib_dir) {
    unload();

    drm_lib = open_lib(lib_dir, "libdrm.so.2");
    gbm_lib = open_lib(lib_dir, "libgbm.so.1");
    egl_lib = open_lib(lib_dir, "libEGL.so.1");
    gles_lib = open_lib(lib_dir, "libGLESv2.so.2");
    if (!drm_lib || !gbm_lib || !egl_lib || !gles_lib) {
        unload();
        return false;
    }

    bool ok = true;
    ok = ok && load_sym(drm_lib, "drmModeAddFB", &drm_mode_add_fb);
    ok = ok && load_sym(drm_lib, "drmModeAddFB2", &drm_mode_add_fb2);
    ok = ok && load_sym(drm_lib, "drmModeRmFB", &drm_mode_rm_fb);
    ok = ok && load_sym(drm_lib, "drmModeSetCrtc", &drm_mode_set_crtc);
    ok = ok && load_sym(drm_lib, "drmModePageFlip", &drm_mode_page_flip);

    ok = ok && load_sym(gbm_lib, "gbm_create_device", &gbm_create_device);
    ok = ok && load_sym(gbm_lib, "gbm_device_destroy", &gbm_device_destroy);
    ok = ok && load_sym(gbm_lib, "gbm_surface_create", &gbm_surface_create);
    ok = ok && load_sym(gbm_lib, "gbm_surface_destroy", &gbm_surface_destroy);
    ok = ok && load_sym(gbm_lib, "gbm_surface_lock_front_buffer", &gbm_surface_lock_front_buffer);
    ok = ok && load_sym(gbm_lib, "gbm_surface_release_buffer", &gbm_surface_release_buffer);
    ok = ok && load_sym(gbm_lib, "gbm_bo_get_width", &gbm_bo_get_width);
    ok = ok && load_sym(gbm_lib, "gbm_bo_get_height", &gbm_bo_get_height);
    ok = ok && load_sym(gbm_lib, "gbm_bo_get_stride", &gbm_bo_get_stride);
    ok = ok && load_sym(gbm_lib, "gbm_bo_get_handle", &gbm_bo_get_handle);
    ok = ok && load_sym(gbm_lib, "gbm_bo_get_user_data", &gbm_bo_get_user_data);
    ok = ok && load_sym(gbm_lib, "gbm_bo_set_user_data", &gbm_bo_set_user_data);

    ok = ok && load_sym(egl_lib, "eglGetProcAddress", &egl_get_proc_address);
    ok = ok && load_sym(egl_lib, "eglGetDisplay", &egl_get_display);
    ok = ok && load_sym(egl_lib, "eglInitialize", &egl_initialize);
    ok = ok && load_sym(egl_lib, "eglTerminate", &egl_terminate);
    ok = ok && load_sym(egl_lib, "eglBindAPI", &egl_bind_api);
    ok = ok && load_sym(egl_lib, "eglChooseConfig", &egl_choose_config);
    ok = ok && load_sym(egl_lib, "eglGetConfigAttrib", &egl_get_config_attrib);
    ok = ok && load_sym(egl_lib, "eglCreateContext", &egl_create_context);
    ok = ok && load_sym(egl_lib, "eglDestroyContext", &egl_destroy_context);
    ok = ok && load_sym(egl_lib, "eglCreateWindowSurface", &egl_create_window_surface);
    ok = ok && load_sym(egl_lib, "eglDestroySurface", &egl_destroy_surface);
    ok = ok && load_sym(egl_lib, "eglMakeCurrent", &egl_make_current);
    ok = ok && load_sym(egl_lib, "eglSwapBuffers", &egl_swap_buffers);
    ok = ok && load_sym(egl_lib, "eglSwapInterval", &egl_swap_interval);
    ok = ok && load_sym(egl_lib, "eglQuerySurface", &egl_query_surface);
    ok = ok && load_sym(egl_lib, "eglQueryString", &egl_query_string);
    ok = ok && load_sym(egl_lib, "eglGetError", &egl_get_error);

    ok = ok && load_sym(gles_lib, "glViewport", &gl.viewport);
    ok = ok && load_sym(gles_lib, "glScissor", &gl.scissor);
    ok = ok && load_sym(gles_lib, "glEnable", &gl.enable);
    ok = ok && load_sym(gles_lib, "glDisable", &gl.disable);
    ok = ok && load_sym(gles_lib, "glClearColor", &gl.clear_color);
    ok = ok && load_sym(gles_lib, "glClear", &gl.clear);
    ok = ok && load_sym(gles_lib, "glBlendFunc", &gl.blend_func);
    ok = ok && load_sym(gles_lib, "glCreateShader", &gl.create_shader);
    ok = ok && load_sym(gles_lib, "glShaderSource", &gl.shader_source);
    ok = ok && load_sym(gles_lib, "glCompileShader", &gl.compile_shader);
    ok = ok && load_sym(gles_lib, "glGetShaderiv", &gl.get_shaderiv);
    ok = ok && load_sym(gles_lib, "glDeleteShader", &gl.delete_shader);
    ok = ok && load_sym(gles_lib, "glCreateProgram", &gl.create_program);
    ok = ok && load_sym(gles_lib, "glAttachShader", &gl.attach_shader);
    ok = ok && load_sym(gles_lib, "glLinkProgram", &gl.link_program);
    ok = ok && load_sym(gles_lib, "glGetProgramiv", &gl.get_programiv);
    ok = ok && load_sym(gles_lib, "glDeleteProgram", &gl.delete_program);
    ok = ok && load_sym(gles_lib, "glUseProgram", &gl.use_program);
    ok = ok && load_sym(gles_lib, "glGetUniformLocation", &gl.get_uniform_location);
    ok = ok && load_sym(gles_lib, "glGetAttribLocation", &gl.get_attrib_location);
    ok = ok && load_sym(gles_lib, "glUniform1i", &gl.uniform1i);
    ok = ok && load_sym(gles_lib, "glUniform1f", &gl.uniform1f);
    ok = ok && load_sym(gles_lib, "glUniform2f", &gl.uniform2f);
    ok = ok && load_sym(gles_lib, "glUniform4f", &gl.uniform4f);
    ok = ok && load_sym(gles_lib, "glVertexAttribPointer", &gl.vertex_attrib_pointer);
    ok = ok && load_sym(gles_lib, "glEnableVertexAttribArray", &gl.enable_vertex_attrib_array);
    ok = ok && load_sym(gles_lib, "glDisableVertexAttribArray", &gl.disable_vertex_attrib_array);
    ok = ok && load_sym(gles_lib, "glDrawArrays", &gl.draw_arrays);
    ok = ok && load_sym(gles_lib, "glGenTextures", &gl.gen_textures);
    ok = ok && load_sym(gles_lib, "glDeleteTextures", &gl.delete_textures);
    ok = ok && load_sym(gles_lib, "glBindTexture", &gl.bind_texture);
    ok = ok && load_sym(gles_lib, "glTexParameteri", &gl.tex_parameteri);
    ok = ok && load_sym(gles_lib, "glPixelStorei", &gl.pixel_storei);
    ok = ok && load_sym(gles_lib, "glTexImage2D", &gl.tex_image_2d);
    ok = ok && load_sym(gles_lib, "glTexSubImage2D", &gl.tex_sub_image_2d);
    ok = ok && load_sym(gles_lib, "glActiveTexture", &gl.active_texture);
    ok = ok && load_sym(gles_lib, "glGetString", &gl.get_string);
    ok = ok && load_sym(gles_lib, "glFinish", &gl.finish);

    if (!ok) {
        unload();
        return false;
    }

    load_egl_ext(*this, "eglGetPlatformDisplayEXT", &egl_get_platform_display_ext);
    return true;
}

void MesaApi::resolve_extensions() {
    load_egl_ext(*this, "eglCreateImageKHR", &egl_create_image_khr);
    load_egl_ext(*this, "eglDestroyImageKHR", &egl_destroy_image_khr);
    load_egl_ext(*this, "glEGLImageTargetTexture2DOES", &gl_egl_image_target_texture_2d);
}

void MesaApi::unload() {
    if (gles_lib) dlclose(gles_lib);
    if (egl_lib) dlclose(egl_lib);
    if (gbm_lib) dlclose(gbm_lib);
    if (drm_lib) dlclose(drm_lib);
    memset(this, 0, sizeof(*this));
}

GlRenderer::GlRenderer()
    : gl_(nullptr),
      mesa_(nullptr),
      egl_dpy_(EGL_NO_DISPLAY),
      initialized_(false),
      fb_w_(0),
      fb_h_(0),
      solid_prog_(0),
      solid_a_pos_(-1),
      solid_u_screen_(-1),
      solid_u_color_(-1),
      tex_prog_(0),
      tex_a_pos_(-1),
      tex_a_uv_(-1),
      tex_u_screen_(-1),
      tex_u_tex_(-1),
      tex_u_uv_min_(-1),
      tex_u_uv_max_(-1),
      tex_u_swap_rb_(-1),
      tex_u_force_opaque_(-1),
      cursor_tex_(0),
      cursor_w_(0),
      cursor_h_(0),
      cursor_cached_(false) {
    memset(cursor_pixels_, 0, sizeof(cursor_pixels_));
}

GlRenderer::~GlRenderer() {
    destroy();
}

bool GlRenderer::compile_shaders() {
    solid_prog_ = link_program(gl_, SOLID_VERT_SRC, SOLID_FRAG_SRC);
    tex_prog_ = link_program(gl_, TEX_VERT_SRC, TEX_FRAG_SRC);
    if (!solid_prog_ || !tex_prog_) {
        return false;
    }

    solid_a_pos_ = gl_->get_attrib_location(solid_prog_, "a_pos");
    solid_u_screen_ = gl_->get_uniform_location(solid_prog_, "u_screen");
    solid_u_color_ = gl_->get_uniform_location(solid_prog_, "u_color");

    tex_a_pos_ = gl_->get_attrib_location(tex_prog_, "a_pos");
    tex_a_uv_ = gl_->get_attrib_location(tex_prog_, "a_uv");
    tex_u_screen_ = gl_->get_uniform_location(tex_prog_, "u_screen");
    tex_u_tex_ = gl_->get_uniform_location(tex_prog_, "u_tex");
    tex_u_uv_min_ = gl_->get_uniform_location(tex_prog_, "u_uv_min");
    tex_u_uv_max_ = gl_->get_uniform_location(tex_prog_, "u_uv_max");
    tex_u_swap_rb_ = gl_->get_uniform_location(tex_prog_, "u_swap_rb");
    tex_u_force_opaque_ = gl_->get_uniform_location(tex_prog_, "u_force_opaque");

    return solid_a_pos_ >= 0 && tex_a_pos_ >= 0 && tex_a_uv_ >= 0;
}

bool GlRenderer::init(const GlDispatch *gl, const MesaApi *mesa_for_dmabuf, EGLDisplay egl_dpy) {
    destroy();
    if (!gl || !gl->viewport || !gl->create_shader || !gl->draw_arrays || !gl->tex_image_2d) {
        return false;
    }
    gl_ = gl;
    mesa_ = mesa_for_dmabuf;
    egl_dpy_ = egl_dpy;
    if (!compile_shaders()) {
        destroy();
        return false;
    }
    initialized_ = true;
    return true;
}

void GlRenderer::destroy() {
    if (gl_) {
        if (cursor_tex_ && gl_->delete_textures) {
            gl_->delete_textures(1, &cursor_tex_);
        }
        if (solid_prog_ && gl_->delete_program) {
            gl_->delete_program(solid_prog_);
        }
        if (tex_prog_ && gl_->delete_program) {
            gl_->delete_program(tex_prog_);
        }
    }
    cursor_tex_ = 0;
    cursor_w_ = 0;
    cursor_h_ = 0;
    cursor_cached_ = false;
    solid_prog_ = 0;
    tex_prog_ = 0;
    gl_ = nullptr;
    mesa_ = nullptr;
    egl_dpy_ = EGL_NO_DISPLAY;
    initialized_ = false;
    fb_w_ = 0;
    fb_h_ = 0;
}

void GlRenderer::begin_frame(int32_t fb_w, int32_t fb_h) {
    if (!initialized_ || fb_w <= 0 || fb_h <= 0) {
        return;
    }
    fb_w_ = fb_w;
    fb_h_ = fb_h;
    gl_->viewport(0, 0, fb_w_, fb_h_);
    gl_->disable(GL_SCISSOR_TEST);
    gl_->disable(GL_DEPTH_TEST);
    gl_->disable(GL_CULL_FACE);
}

void GlRenderer::set_scissor(const gfx::Rect *clip) {
    if (!clip) {
        gl_->disable(GL_SCISSOR_TEST);
        return;
    }
    gfx::Rect full{0, 0, fb_w_, fb_h_};
    gfx::Rect c = full.intersect(*clip);
    if (c.empty()) {
        gl_->enable(GL_SCISSOR_TEST);
        gl_->scissor(0, 0, 0, 0);
        return;
    }
    GLint gl_y = fb_h_ - static_cast<GLint>(c.bottom());
    gl_->enable(GL_SCISSOR_TEST);
    gl_->scissor(c.x, gl_y, c.w, c.h);
}

void GlRenderer::clear(gfx::Color color) {
    if (!initialized_) {
        return;
    }
    gl_->disable(GL_SCISSOR_TEST);
    gl_->disable(GL_BLEND);
    gl_->clear_color(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, 1.0f);
    gl_->clear(GL_COLOR_BUFFER_BIT);
}

void GlRenderer::fill_rect(gfx::Rect rect, gfx::Color color) {
    if (!initialized_ || rect.empty() || color.a == 0 || fb_w_ <= 0 || fb_h_ <= 0) {
        return;
    }
    gfx::Rect clipped = gfx::Rect{0, 0, fb_w_, fb_h_}.intersect(rect);
    if (clipped.empty()) {
        return;
    }

    gl_->disable(GL_SCISSOR_TEST);
    float a = color.a / 255.0f;
    if (color.a < 255) {
        gl_->enable(GL_BLEND);
        gl_->blend_func(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        gl_->disable(GL_BLEND);
    }

    const float x0 = static_cast<float>(clipped.x);
    const float y0 = static_cast<float>(clipped.y);
    const float x1 = static_cast<float>(clipped.right());
    const float y1 = static_cast<float>(clipped.bottom());
    const float verts[8] = {x0, y0, x1, y0, x0, y1, x1, y1};

    gl_->use_program(solid_prog_);
    gl_->uniform2f(solid_u_screen_, static_cast<float>(fb_w_), static_cast<float>(fb_h_));
    gl_->uniform4f(solid_u_color_, (color.r / 255.0f) * a, (color.g / 255.0f) * a,
                   (color.b / 255.0f) * a, a);
    gl_->enable_vertex_attrib_array(static_cast<GLuint>(solid_a_pos_));
    gl_->vertex_attrib_pointer(static_cast<GLuint>(solid_a_pos_), 2, GL_FLOAT, GL_FALSE, 0, verts);
    gl_->draw_arrays(GL_TRIANGLE_STRIP, 0, 4);
    gl_->disable_vertex_attrib_array(static_cast<GLuint>(solid_a_pos_));
}

SurfaceTexture GlRenderer::upload_shm(SurfaceTexture existing, const void *pixels, int32_t width,
                                      int32_t height, uint32_t stride_bytes, BufferFormat format,
                                      const gfx::Rect *damage) {
    if (!initialized_ || !pixels || width <= 0 || height <= 0 || width > MAX_SURFACE_DIM ||
        height > MAX_SURFACE_DIM) {
        return nullptr;
    }
    uint64_t pixel_count = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixel_count == 0 || pixel_count > MAX_SURFACE_PIXELS ||
        static_cast<uint64_t>(stride_bytes) < static_cast<uint64_t>(width) * sizeof(uint32_t)) {
        return nullptr;
    }

    auto *old_tex = static_cast<GlTexture *>(existing);
    bool reuse = old_tex && !old_tex->egl_image && old_tex->id != 0 && old_tex->width == width &&
                 old_tex->height == height;

    gfx::Rect full{0, 0, width, height};
    gfx::Rect copy_rect = full;
    if (reuse && damage && old_tex->format == format) {
        copy_rect = full.intersect(*damage);
        if (copy_rect.empty()) {
            return existing;
        }
    }

    GlTexture *tex = reuse ? old_tex : static_cast<GlTexture *>(calloc(1, sizeof(GlTexture)));
    if (!tex) {
        return nullptr;
    }
    if (!reuse) {
        gl_->gen_textures(1, &tex->id);
        if (tex->id == 0) {
            free(tex);
            return nullptr;
        }
        tex->width = width;
        tex->height = height;
        tex->egl_image = nullptr;
    }
    tex->format = format;
    tex->swap_rb = true;

    const void *upload_ptr = nullptr;
    uint8_t *packed = nullptr;
    const auto *src_base = static_cast<const uint8_t *>(pixels);

    if (copy_rect.x == 0 && copy_rect.w == width &&
        stride_bytes == static_cast<uint32_t>(width) * 4u) {
        upload_ptr = src_base + static_cast<size_t>(copy_rect.y) * stride_bytes;
    } else {
        size_t row_bytes = static_cast<size_t>(copy_rect.w) * 4u;
        packed = static_cast<uint8_t *>(malloc(row_bytes * static_cast<size_t>(copy_rect.h)));
        if (!packed) {
            if (!reuse) {
                gl_->delete_textures(1, &tex->id);
                free(tex);
            }
            return nullptr;
        }
        for (int32_t y = 0; y < copy_rect.h; y++) {
            const uint8_t *src_row =
                src_base + static_cast<size_t>(copy_rect.y + y) * stride_bytes +
                static_cast<size_t>(copy_rect.x) * 4u;
            memcpy(packed + static_cast<size_t>(y) * row_bytes, src_row, row_bytes);
        }
        upload_ptr = packed;
    }

    gl_->bind_texture(GL_TEXTURE_2D, tex->id);
    gl_->pixel_storei(GL_UNPACK_ALIGNMENT, 4);
    if (!reuse) {
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl_->tex_image_2d(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                          upload_ptr);
        if (old_tex) {
            destroy_texture(old_tex);
        }
    } else {
        gl_->tex_sub_image_2d(GL_TEXTURE_2D, 0, copy_rect.x, copy_rect.y, copy_rect.w, copy_rect.h,
                              GL_RGBA, GL_UNSIGNED_BYTE, upload_ptr);
    }

    free(packed);
    return tex;
}

SurfaceTexture GlRenderer::import_dmabuf(SurfaceTexture existing, const DmabufParams &params,
                                         BufferFormat *out_format) {
    if (!initialized_ || !mesa_ || egl_dpy_ == EGL_NO_DISPLAY || !mesa_->egl_create_image_khr ||
        !mesa_->egl_destroy_image_khr || !mesa_->gl_egl_image_target_texture_2d) {
        return nullptr;
    }
    if (params.width <= 0 || params.height <= 0 || params.width > MAX_SURFACE_DIM ||
        params.height > MAX_SURFACE_DIM || params.plane_count < 1 || params.plane_count > 4) {
        return nullptr;
    }
    uint64_t pixel_count =
        static_cast<uint64_t>(params.width) * static_cast<uint64_t>(params.height);
    if (pixel_count == 0 || pixel_count > MAX_SURFACE_PIXELS) {
        return nullptr;
    }

    BufferFormat fmt = BufferFormat::Argb8888;
    if (params.format == FOURCC_ARGB8888) {
        fmt = BufferFormat::Argb8888;
    } else if (params.format == FOURCC_XRGB8888) {
        fmt = BufferFormat::Xrgb8888;
    } else {
        return nullptr;
    }

    EGLint attribs[48];
    int idx = 0;
    attribs[idx++] = EGL_WIDTH;
    attribs[idx++] = params.width;
    attribs[idx++] = EGL_HEIGHT;
    attribs[idx++] = params.height;
    attribs[idx++] = EXT_DMA_BUF_FOURCC;
    attribs[idx++] = static_cast<EGLint>(params.format);

    static const EGLint fd_keys[4] = {EXT_DMA_BUF_P0_FD, EXT_DMA_BUF_P1_FD, EXT_DMA_BUF_P2_FD,
                                      EXT_DMA_BUF_P3_FD};
    static const EGLint off_keys[4] = {EXT_DMA_BUF_P0_OFF, EXT_DMA_BUF_P1_OFF, EXT_DMA_BUF_P2_OFF,
                                       EXT_DMA_BUF_P3_OFF};
    static const EGLint pitch_keys[4] = {EXT_DMA_BUF_P0_PITCH, EXT_DMA_BUF_P1_PITCH,
                                         EXT_DMA_BUF_P2_PITCH, EXT_DMA_BUF_P3_PITCH};
    static const EGLint mod_lo_keys[4] = {EXT_DMA_BUF_P0_MOD_LO, EXT_DMA_BUF_P1_MOD_LO,
                                          EXT_DMA_BUF_P2_MOD_LO, EXT_DMA_BUF_P3_MOD_LO};
    static const EGLint mod_hi_keys[4] = {EXT_DMA_BUF_P0_MOD_HI, EXT_DMA_BUF_P1_MOD_HI,
                                          EXT_DMA_BUF_P2_MOD_HI, EXT_DMA_BUF_P3_MOD_HI};

    bool has_mod = (params.modifier != MOD_INVALID);
    for (int p = 0; p < params.plane_count; p++) {
        if (params.fds[p] < 0 || params.strides[p] == 0) {
            return nullptr;
        }
        attribs[idx++] = fd_keys[p];
        attribs[idx++] = params.fds[p];
        attribs[idx++] = off_keys[p];
        attribs[idx++] = static_cast<EGLint>(params.offsets[p]);
        attribs[idx++] = pitch_keys[p];
        attribs[idx++] = static_cast<EGLint>(params.strides[p]);
        if (has_mod) {
            attribs[idx++] = mod_lo_keys[p];
            attribs[idx++] = static_cast<EGLint>(params.modifier & 0xffffffffULL);
            attribs[idx++] = mod_hi_keys[p];
            attribs[idx++] = static_cast<EGLint>((params.modifier >> 32) & 0xffffffffULL);
        }
    }
    attribs[idx++] = EGL_NONE;

    EGLImageKHR img = mesa_->egl_create_image_khr(egl_dpy_, EGL_NO_CONTEXT, EXT_LINUX_DMA_BUF,
                                                  nullptr, attribs);
    if (img == EGL_NO_IMAGE_KHR) {
        return nullptr;
    }

    auto *tex = static_cast<GlTexture *>(calloc(1, sizeof(GlTexture)));
    if (!tex) {
        mesa_->egl_destroy_image_khr(egl_dpy_, img);
        return nullptr;
    }
    gl_->gen_textures(1, &tex->id);
    if (tex->id == 0) {
        mesa_->egl_destroy_image_khr(egl_dpy_, img);
        free(tex);
        return nullptr;
    }

    tex->width = params.width;
    tex->height = params.height;
    tex->format = fmt;
    tex->swap_rb = false;
    tex->egl_image = img;

    gl_->bind_texture(GL_TEXTURE_2D, tex->id);
    gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    mesa_->gl_egl_image_target_texture_2d(GL_TEXTURE_2D, img);

    if (existing) {
        destroy_texture(existing);
    }
    if (out_format) {
        *out_format = fmt;
    }
    return tex;
}

void GlRenderer::destroy_texture(SurfaceTexture tex_ptr) {
    auto *tex = static_cast<GlTexture *>(tex_ptr);
    if (!tex) {
        return;
    }
    if (gl_ && tex->id != 0 && gl_->delete_textures) {
        gl_->delete_textures(1, &tex->id);
    }
    if (tex->egl_image && mesa_ && mesa_->egl_destroy_image_khr && egl_dpy_ != EGL_NO_DISPLAY) {
        mesa_->egl_destroy_image_khr(egl_dpy_, tex->egl_image);
    }
    free(tex);
}

void GlRenderer::blit_texture(SurfaceTexture tex_ptr, int32_t dst_x, int32_t dst_y,
                              const gfx::Rect *clip) {
    auto *tex = static_cast<GlTexture *>(tex_ptr);
    if (!tex) {
        return;
    }
    gfx::Rect r{0, 0, tex->width, tex->height};
    gfx::Rect dst{dst_x, dst_y, tex->width, tex->height};
    blit_texture_scaled(tex_ptr, r, dst, clip);
}

void GlRenderer::blit_texture_scaled(SurfaceTexture tex_ptr, gfx::Rect src_rect, gfx::Rect dst_rect,
                                     const gfx::Rect *clip) {
    auto *tex = static_cast<GlTexture *>(tex_ptr);
    if (!initialized_ || !tex || tex->id == 0 || tex->width <= 0 || tex->height <= 0 ||
        dst_rect.empty() || fb_w_ <= 0 || fb_h_ <= 0) {
        return;
    }
    gfx::Rect src = gfx::Rect{0, 0, tex->width, tex->height}.intersect(src_rect);
    if (src.empty()) {
        return;
    }

    gfx::Rect vis{0, 0, fb_w_, fb_h_};
    if (clip) {
        vis = vis.intersect(*clip);
    }
    vis = vis.intersect(dst_rect);
    if (vis.empty()) {
        return;
    }

    set_scissor(clip);
    if (tex->format == BufferFormat::Xrgb8888) {
        gl_->disable(GL_BLEND);
    } else {
        gl_->enable(GL_BLEND);
        gl_->blend_func(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }

    bool one_to_one = (src.w == dst_rect.w && src.h == dst_rect.h);
    GLint filter = one_to_one ? GL_NEAREST : GL_LINEAR;

    gl_->active_texture(GL_TEXTURE0);
    gl_->bind_texture(GL_TEXTURE_2D, tex->id);
    gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);

    const float tw = static_cast<float>(tex->width);
    const float th = static_cast<float>(tex->height);
    const float u0 = static_cast<float>(src.x) / tw;
    const float v0 = static_cast<float>(src.y) / th;
    const float u1 = static_cast<float>(src.right()) / tw;
    const float v1 = static_cast<float>(src.bottom()) / th;

    /* Clamp bilinear taps inside the source sub-rectangle matching sample_bilinear_argb(). */
    const float half_u = 0.5f / tw;
    const float half_v = 0.5f / th;
    const float uv_min_x = (u0 + half_u <= u1 - half_u) ? (u0 + half_u) : (u0 + u1) * 0.5f;
    const float uv_min_y = (v0 + half_v <= v1 - half_v) ? (v0 + half_v) : (v0 + v1) * 0.5f;
    const float uv_max_x = (u1 - half_u >= u0 + half_u) ? (u1 - half_u) : (u0 + u1) * 0.5f;
    const float uv_max_y = (v1 - half_v >= v0 + half_v) ? (v1 - half_v) : (v0 + v1) * 0.5f;

    const float x0 = static_cast<float>(dst_rect.x);
    const float y0 = static_cast<float>(dst_rect.y);
    const float x1 = static_cast<float>(dst_rect.right());
    const float y1 = static_cast<float>(dst_rect.bottom());
    const float verts[8] = {x0, y0, x1, y0, x0, y1, x1, y1};
    const float uvs[8] = {u0, v0, u1, v0, u0, v1, u1, v1};

    gl_->use_program(tex_prog_);
    gl_->uniform2f(tex_u_screen_, static_cast<float>(fb_w_), static_cast<float>(fb_h_));
    gl_->uniform1i(tex_u_tex_, 0);
    gl_->uniform2f(tex_u_uv_min_, one_to_one ? u0 : uv_min_x, one_to_one ? v0 : uv_min_y);
    gl_->uniform2f(tex_u_uv_max_, one_to_one ? u1 : uv_max_x, one_to_one ? v1 : uv_max_y);
    gl_->uniform1f(tex_u_swap_rb_, tex->swap_rb ? 1.0f : 0.0f);
    gl_->uniform1f(tex_u_force_opaque_, tex->format == BufferFormat::Xrgb8888 ? 1.0f : 0.0f);

    gl_->enable_vertex_attrib_array(static_cast<GLuint>(tex_a_pos_));
    gl_->enable_vertex_attrib_array(static_cast<GLuint>(tex_a_uv_));
    gl_->vertex_attrib_pointer(static_cast<GLuint>(tex_a_pos_), 2, GL_FLOAT, GL_FALSE, 0, verts);
    gl_->vertex_attrib_pointer(static_cast<GLuint>(tex_a_uv_), 2, GL_FLOAT, GL_FALSE, 0, uvs);
    gl_->draw_arrays(GL_TRIANGLE_STRIP, 0, 4);
    gl_->disable_vertex_attrib_array(static_cast<GLuint>(tex_a_pos_));
    gl_->disable_vertex_attrib_array(static_cast<GLuint>(tex_a_uv_));
    gl_->disable(GL_SCISSOR_TEST);
}

void GlRenderer::draw_cursor(const gfx::Cursor &cursor, const gfx::Rect *clip) {
    if (!initialized_ || !cursor.visible() || cursor.using_hardware()) {
        return;
    }
    const gfx::CursorSprite &sp = cursor.sprite();
    if (!sp.valid() || sp.width <= 0 || sp.height <= 0 || sp.width > gfx::CURSOR_MAX_DIM ||
        sp.height > gfx::CURSOR_MAX_DIM) {
        return;
    }

    size_t n_px = static_cast<size_t>(sp.width) * static_cast<size_t>(sp.height);
    bool same = cursor_cached_ && cursor_tex_ != 0 && cursor_w_ == sp.width &&
                cursor_h_ == sp.height &&
                memcmp(cursor_pixels_, sp.pixels, n_px * sizeof(uint32_t)) == 0;
    if (!same) {
        if (cursor_tex_ == 0) {
            gl_->gen_textures(1, &cursor_tex_);
            if (cursor_tex_ == 0) {
                return;
            }
        }
        uint32_t premul[gfx::CURSOR_MAX_DIM * gfx::CURSOR_MAX_DIM];
        for (size_t i = 0; i < n_px; i++) {
            premul[i] = premultiply_argb(sp.pixels[i]);
        }
        gl_->bind_texture(GL_TEXTURE_2D, cursor_tex_);
        gl_->pixel_storei(GL_UNPACK_ALIGNMENT, 4);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl_->tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl_->tex_image_2d(GL_TEXTURE_2D, 0, GL_RGBA, sp.width, sp.height, 0, GL_RGBA,
                          GL_UNSIGNED_BYTE, premul);
        memcpy(cursor_pixels_, sp.pixels, n_px * sizeof(uint32_t));
        cursor_w_ = sp.width;
        cursor_h_ = sp.height;
        cursor_cached_ = true;
    }

    GlTexture wrap{};
    wrap.id = cursor_tex_;
    wrap.width = sp.width;
    wrap.height = sp.height;
    wrap.format = BufferFormat::Argb8888;
    wrap.swap_rb = true;
    wrap.egl_image = nullptr;

    gfx::Rect src{0, 0, sp.width, sp.height};
    gfx::Rect dst{cursor.x() - sp.hot_x, cursor.y() - sp.hot_y, sp.width, sp.height};
    blit_texture_scaled(&wrap, src, dst, clip);
}

GbmOutput::GbmOutput()
    : mgr_(nullptr),
      hotplug_fd_(-1),
      gbm_surf_(nullptr),
      egl_surf_(EGL_NO_SURFACE),
      front_bo_(nullptr),
      pending_bo_(nullptr),
      initialized_(false),
      in_frame_(false),
      flip_pending_(false),
      flip_completed_(false),
      hw_cursor_(false),
      crtc_set_(false),
      flip_count_(0),
      pending_cookie_(0),
      next_cookie_(1) {
    memset(&dev_, 0, sizeof(dev_));
    dev_.fd = -1;
    dev_.preferred_mode_idx = -1;
    memset(name_, 0, sizeof(name_));
}

GbmOutput::~GbmOutput() {
    destroy();
}

bool GbmOutput::create_surfaces(uint32_t width, uint32_t height) {
    if (!mgr_ || !mgr_->gbm_device() || width == 0 || height == 0) {
        return false;
    }
    MesaApi &mesa = mgr_->mesa();
    gbm_surf_ = mesa.gbm_surface_create(mgr_->gbm_device(), width, height, GBM_FORMAT_XRGB8888,
                                        GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!gbm_surf_) {
        printf("[ERR] compositor: gbm_surface_create(%ux%u) failed on %s\n", width, height, name_);
        return false;
    }
    egl_surf_ = mesa.egl_create_window_surface(mgr_->egl_display(), mgr_->egl_config(),
                                               reinterpret_cast<EGLNativeWindowType>(gbm_surf_),
                                               nullptr);
    if (egl_surf_ == EGL_NO_SURFACE) {
        printf("[ERR] compositor: eglCreateWindowSurface failed on %s (err=0x%x)\n", name_,
               mesa.egl_get_error());
        mesa.gbm_surface_destroy(gbm_surf_);
        gbm_surf_ = nullptr;
        return false;
    }
    return true;
}

void GbmOutput::destroy_surfaces() {
    if (!mgr_) {
        return;
    }
    MesaApi &mesa = mgr_->mesa();
    if (egl_surf_ != EGL_NO_SURFACE && mgr_->egl_display() != EGL_NO_DISPLAY) {
        mesa.egl_make_current(mgr_->egl_display(), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        mesa.egl_destroy_surface(mgr_->egl_display(), egl_surf_);
        egl_surf_ = EGL_NO_SURFACE;
    }
    if (gbm_surf_) {
        if (pending_bo_) {
            mesa.gbm_surface_release_buffer(gbm_surf_, pending_bo_);
            pending_bo_ = nullptr;
        }
        if (front_bo_) {
            mesa.gbm_surface_release_buffer(gbm_surf_, front_bo_);
            front_bo_ = nullptr;
        }
        mesa.gbm_surface_destroy(gbm_surf_);
        gbm_surf_ = nullptr;
    }
}

bool GbmOutput::make_current() {
    if (!mgr_ || mgr_->egl_display() == EGL_NO_DISPLAY || mgr_->egl_context() == EGL_NO_CONTEXT ||
        egl_surf_ == EGL_NO_SURFACE) {
        return false;
    }
    return mgr_->mesa().egl_make_current(mgr_->egl_display(), egl_surf_, egl_surf_,
                                         mgr_->egl_context()) == EGL_TRUE;
}

bool GbmOutput::ensure_fb_for_bo(struct gbm_bo *bo, uint32_t *out_fb_id) {
    if (!bo || !out_fb_id || !mgr_) {
        return false;
    }
    MesaApi &mesa = mgr_->mesa();
    auto *fb = static_cast<GbmFbData *>(mesa.gbm_bo_get_user_data(bo));
    if (fb && fb->fb_id != 0) {
        *out_fb_id = fb->fb_id;
        return true;
    }

    uint32_t w = mesa.gbm_bo_get_width(bo);
    uint32_t h = mesa.gbm_bo_get_height(bo);
    uint32_t stride = mesa.gbm_bo_get_stride(bo);
    uint32_t handle = mesa.gbm_bo_get_handle(bo).u32;
    uint32_t fb_id = 0;

    if (mesa.drm_mode_add_fb(dev_.fd, w, h, 24, 32, stride, handle, &fb_id) != 0) {
        uint32_t handles[4] = {handle, 0, 0, 0};
        uint32_t pitches[4] = {stride, 0, 0, 0};
        uint32_t offsets[4] = {0, 0, 0, 0};
        if (mesa.drm_mode_add_fb2(dev_.fd, w, h, FOURCC_XRGB8888, handles, pitches, offsets, &fb_id,
                                  0) != 0) {
            return false;
        }
    }

    fb = static_cast<GbmFbData *>(calloc(1, sizeof(GbmFbData)));
    if (!fb) {
        mesa.drm_mode_rm_fb(dev_.fd, fb_id);
        return false;
    }
    fb->drm_fd = dev_.fd;
    fb->fb_id = fb_id;
    fb->drm_mode_rm_fb = mesa.drm_mode_rm_fb;
    mesa.gbm_bo_set_user_data(bo, fb, &destroy_gbm_fb);
    *out_fb_id = fb_id;
    return true;
}

bool GbmOutput::render_initial_frame() {
    if (!mgr_ || !make_current()) {
        return false;
    }
    MesaApi &mesa = mgr_->mesa();
    mesa.gl.viewport(0, 0, static_cast<GLsizei>(dev_.mode.hdisplay),
                     static_cast<GLsizei>(dev_.mode.vdisplay));
    mesa.gl.disable(GL_SCISSOR_TEST);
    mesa.gl.disable(GL_BLEND);
    mesa.gl.clear_color(0x12 / 255.0f, 0x1c / 255.0f, 0x2e / 255.0f, 1.0f);
    mesa.gl.clear(GL_COLOR_BUFFER_BIT);
    if (!mesa.egl_swap_buffers(mgr_->egl_display(), egl_surf_)) {
        return false;
    }
    struct gbm_bo *bo = mesa.gbm_surface_lock_front_buffer(gbm_surf_);
    if (!bo) {
        return false;
    }
    uint32_t fb_id = 0;
    if (!ensure_fb_for_bo(bo, &fb_id)) {
        mesa.gbm_surface_release_buffer(gbm_surf_, bo);
        return false;
    }
    if (mesa.drm_mode_set_crtc(dev_.fd, dev_.crtc_id, fb_id, 0, 0, &dev_.connector_id, 1,
                               &dev_.mode) != 0) {
        mesa.gbm_surface_release_buffer(gbm_surf_, bo);
        return false;
    }
    if (front_bo_) {
        mesa.gbm_surface_release_buffer(gbm_surf_, front_bo_);
    }
    front_bo_ = bo;
    crtc_set_ = true;
    return true;
}

bool GbmOutput::init_managed(const struct drm_device &dev, const char *mode_spec,
                             GbmOutputManager *mgr, int hotplug_fd) {
    destroy();
    if (!mgr) {
        return false;
    }
    dev_ = dev;
    mgr_ = mgr;
    hotplug_fd_ = hotplug_fd;

    snprintf(name_, sizeof(name_), "%s-%u", drm_connector_type_name(dev_.connector_type),
             dev_.connector_type_id);

    if (mode_spec && mode_spec[0]) {
        uint32_t mw = 0, mh = 0, mhz = 0;
        if (drm_parse_mode_spec(mode_spec, &mw, &mh, &mhz) < 0) {
            printf("[ERR] compositor: invalid mode '%s' for %s (expected WxH or WxH@HZ)\n",
                   mode_spec, name_);
            drm_close(&dev_);
            mgr_ = nullptr;
            return false;
        }
        int idx = drm_find_mode(dev_.modes, dev_.mode_count, mw, mh, mhz);
        if (idx < 0) {
            printf("[ERR] compositor: mode '%s' not supported on %s\n", mode_spec, name_);
            drm_close(&dev_);
            mgr_ = nullptr;
            return false;
        }
        drm_set_mode(&dev_, &dev_.modes[idx]);
    }

    if (!create_surfaces(dev_.mode.hdisplay, dev_.mode.vdisplay)) {
        drm_close(&dev_);
        mgr_ = nullptr;
        return false;
    }
    if (!make_current()) {
        destroy_surfaces();
        drm_close(&dev_);
        mgr_ = nullptr;
        return false;
    }

    /* Check GL renderer on first output and reject pure software GL fallback inside Mesa
     * (allow virgl even if host virglrenderer reports e.g. "virgl (LLVMPIPE ...)"). */
    const GLubyte *ren_u = mgr_->mesa().gl.get_string(GL_RENDERER);
    const char *ren = reinterpret_cast<const char *>(ren_u);
    if (!ren || (!str_contains_ci(ren, "virgl") &&
                 (str_contains_ci(ren, "softpipe") || str_contains_ci(ren, "llvmpipe") ||
                  str_contains_ci(ren, "swrast")))) {
        printf("[INIT] compositor: Mesa GL renderer '%s' is software; falling back to gfx::Canvas\n",
               ren ? ren : "(null)");
        destroy_surfaces();
        drm_close(&dev_);
        mgr_ = nullptr;
        return false;
    }

    if (!mgr_->renderer().initialized()) {
        if (!mgr_->renderer().init(&mgr_->mesa().gl, &mgr_->mesa(), mgr_->egl_display())) {
            destroy_surfaces();
            drm_close(&dev_);
            mgr_ = nullptr;
            return false;
        }
    }

    if (!render_initial_frame()) {
        printf("[ERR] compositor: initial GBM scanout failed on %s: %s\n", name_, strerror(errno));
        destroy_surfaces();
        drm_close(&dev_);
        mgr_ = nullptr;
        return false;
    }

    initialized_ = true;
    in_frame_ = false;
    flip_pending_ = false;
    flip_completed_ = false;
    hw_cursor_ = false;
    flip_count_ = 0;
    pending_cookie_ = 0;
    return true;
}

void GbmOutput::destroy() {
    hotplug_fd_ = -1;
    if (initialized_) {
        drm_restore_crtc(&dev_);
        destroy_surfaces();
        drm_close(&dev_);
        initialized_ = false;
    }
    mgr_ = nullptr;
    in_frame_ = false;
    flip_pending_ = false;
    flip_completed_ = false;
    hw_cursor_ = false;
    crtc_set_ = false;
    pending_cookie_ = 0;
}

void GbmOutput::mark_flip_completed(const struct drm_flip_event &ev) {
    (void)ev;
    if (!initialized_ || !flip_pending_ || !mgr_) {
        return;
    }
    if (front_bo_) {
        mgr_->mesa().gbm_surface_release_buffer(gbm_surf_, front_bo_);
    }
    front_bo_ = pending_bo_;
    pending_bo_ = nullptr;
    flip_pending_ = false;
    pending_cookie_ = 0;
    flip_completed_ = true;
    flip_count_++;
}

bool GbmOutput::refresh_mode_from_hotplug() {
    if (!initialized_ || !mgr_) {
        return false;
    }
    if (drm_refresh_modes(&dev_) < 0 || dev_.preferred_mode_idx < 0) {
        return false;
    }
    const struct drm_mode_modeinfo *pref = &dev_.modes[dev_.preferred_mode_idx];
    if (drm_modes_equal(pref, &dev_.mode)) {
        return false;
    }

    struct drm_mode_modeinfo old_mode = dev_.mode;
    drm_set_mode(&dev_, pref);
    destroy_surfaces();
    if (!create_surfaces(pref->hdisplay, pref->vdisplay) || !render_initial_frame()) {
        destroy_surfaces();
        drm_set_mode(&dev_, &old_mode);
        create_surfaces(old_mode.hdisplay, old_mode.vdisplay);
        render_initial_frame();
        return false;
    }
    in_frame_ = false;
    flip_pending_ = false;
    flip_completed_ = false;
    pending_cookie_ = 0;
    return true;
}

bool GbmOutput::s_begin_frame(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || self->flip_pending_ || !self->mgr_) {
        return false;
    }
    if (!self->make_current()) {
        return false;
    }
    self->mgr_->renderer().begin_frame(static_cast<int32_t>(self->dev_.mode.hdisplay),
                                       static_cast<int32_t>(self->dev_.mode.vdisplay));
    self->in_frame_ = true;
    return true;
}

void GbmOutput::s_clear(void *ctx, gfx::Color color) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->in_frame_ || !self->mgr_) {
        return;
    }
    self->mgr_->renderer().clear(color);
}

void GbmOutput::s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->in_frame_ || !self->mgr_) {
        return;
    }
    self->mgr_->renderer().fill_rect(rect, color);
}

SurfaceTexture GbmOutput::s_upload_shm(void *ctx, SurfaceTexture existing, const void *pixels,
                                       int32_t width, int32_t height, uint32_t stride_bytes,
                                       BufferFormat format, const gfx::Rect *damage) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || !self->mgr_ || !self->make_current()) {
        return nullptr;
    }
    return self->mgr_->renderer().upload_shm(existing, pixels, width, height, stride_bytes, format,
                                             damage);
}

void GbmOutput::s_destroy_texture(void *ctx, SurfaceTexture tex) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->mgr_ || !tex) {
        return;
    }
    if (self->egl_surf_ != EGL_NO_SURFACE) {
        self->make_current();
    }
    self->mgr_->renderer().destroy_texture(tex);
}

void GbmOutput::s_blit_texture(void *ctx, SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                               const gfx::Rect *clip) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->in_frame_ || !self->mgr_) {
        return;
    }
    self->mgr_->renderer().blit_texture(tex, dst_x, dst_y, clip);
}

void GbmOutput::s_blit_texture_scaled(void *ctx, SurfaceTexture tex, gfx::Rect src_rect,
                                      gfx::Rect dst_rect, const gfx::Rect *clip) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->in_frame_ || !self->mgr_) {
        return;
    }
    self->mgr_->renderer().blit_texture_scaled(tex, src_rect, dst_rect, clip);
}

void GbmOutput::s_draw_cursor(void *ctx, const gfx::Cursor &cursor, const gfx::Rect *clip) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->in_frame_ || !self->mgr_) {
        return;
    }
    self->mgr_->renderer().draw_cursor(cursor, clip);
}

bool GbmOutput::s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                          bool *out_flip_pending) {
    (void)damage;
    (void)damage_count;
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->in_frame_ || self->flip_pending_ || !self->mgr_) {
        return false;
    }
    self->in_frame_ = false;
    MesaApi &mesa = self->mgr_->mesa();
    if (!self->make_current()) {
        return false;
    }
    if (!mesa.egl_swap_buffers(self->mgr_->egl_display(), self->egl_surf_)) {
        return false;
    }

    struct gbm_bo *next_bo = mesa.gbm_surface_lock_front_buffer(self->gbm_surf_);
    if (!next_bo) {
        return false;
    }
    uint32_t fb_id = 0;
    if (!self->ensure_fb_for_bo(next_bo, &fb_id)) {
        mesa.gbm_surface_release_buffer(self->gbm_surf_, next_bo);
        return false;
    }

    uint64_t cookie = self->next_cookie_++;
    if (cookie == 0) {
        cookie = self->next_cookie_++;
    }
    if (!self->crtc_set_) {
        if (mesa.drm_mode_set_crtc(self->dev_.fd, self->dev_.crtc_id, fb_id, 0, 0,
                                   &self->dev_.connector_id, 1, &self->dev_.mode) != 0) {
            mesa.gbm_surface_release_buffer(self->gbm_surf_, next_bo);
            return false;
        }
        if (self->front_bo_) {
            mesa.gbm_surface_release_buffer(self->gbm_surf_, self->front_bo_);
        }
        self->front_bo_ = next_bo;
        self->crtc_set_ = true;
        self->flip_count_++;
        if (out_flip_pending) {
            *out_flip_pending = false;
        }
        return true;
    }

    if (mesa.drm_mode_page_flip(self->dev_.fd, self->dev_.crtc_id, fb_id, DRM_MODE_PAGE_FLIP_EVENT,
                                reinterpret_cast<void *>(static_cast<uintptr_t>(cookie))) != 0) {
        if (mesa.drm_mode_set_crtc(self->dev_.fd, self->dev_.crtc_id, fb_id, 0, 0,
                                   &self->dev_.connector_id, 1, &self->dev_.mode) != 0) {
            mesa.gbm_surface_release_buffer(self->gbm_surf_, next_bo);
            return false;
        }
        if (self->front_bo_) {
            mesa.gbm_surface_release_buffer(self->gbm_surf_, self->front_bo_);
        }
        self->front_bo_ = next_bo;
        self->flip_count_++;
        if (out_flip_pending) {
            *out_flip_pending = false;
        }
        return true;
    }

    self->pending_bo_ = next_bo;
    self->pending_cookie_ = cookie;
    self->flip_pending_ = true;
    self->flip_completed_ = false;
    if (out_flip_pending) {
        *out_flip_pending = true;
    }
    return true;
}

bool GbmOutput::s_handle_page_flip(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || !self->mgr_) {
        return false;
    }
    self->mgr_->pump_flip_events();
    if (self->flip_completed_) {
        self->flip_completed_ = false;
        return true;
    }
    return false;
}

bool GbmOutput::s_handle_hotplug(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || self->hotplug_fd_ < 0 || !self->mgr_) {
        return false;
    }
    if (!self->mgr_->poll_hotplug(self)) {
        return false;
    }
    return self->refresh_mode_from_hotplug();
}

int GbmOutput::s_drm_fd(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    return self->initialized_ ? self->dev_.fd : -1;
}

int GbmOutput::s_hotplug_fd(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    return self->initialized_ ? self->hotplug_fd_ : -1;
}

OutputInfo GbmOutput::s_info(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    OutputInfo info{};
    if (!self->initialized_) {
        return info;
    }
    info.width = static_cast<int32_t>(self->dev_.mode.hdisplay);
    info.height = static_cast<int32_t>(self->dev_.mode.vdisplay);
    info.refresh_hz = drm_mode_refresh_hz(&self->dev_.mode);
    info.mm_width = self->dev_.mm_width;
    info.mm_height = self->dev_.mm_height;
    info.flip_count = self->flip_count_;
    info.hw_cursor = self->hw_cursor_;
    info.gpu = true;
    snprintf(info.name, sizeof(info.name), "%s", self->name_);
    return info;
}

bool GbmOutput::s_attach_cursor(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || !cursor) {
        return false;
    }
    if (!cursor->attach_drm(&self->dev_, mode)) {
        self->hw_cursor_ = false;
        return false;
    }
    self->hw_cursor_ = cursor->using_hardware();
    return true;
}

void GbmOutput::s_detach_cursor(void *ctx, gfx::Cursor *cursor) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (cursor) {
        cursor->detach_drm();
    }
    self->hw_cursor_ = false;
}

void GbmOutput::s_suspend(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_) {
        return;
    }
    if (self->pending_bo_ && self->mgr_ && self->gbm_surf_) {
        self->mgr_->mesa().gbm_surface_release_buffer(self->gbm_surf_, self->pending_bo_);
        self->pending_bo_ = nullptr;
    }
    drm_suspend_crtc(&self->dev_);
    self->in_frame_ = false;
    self->flip_pending_ = false;
    self->flip_completed_ = false;
    self->pending_cookie_ = 0;
    if (!self->dev_.shared_fd) {
        drm_drop_master(self->dev_.fd);
    }
}

bool GbmOutput::s_resume(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || !self->mgr_) {
        return false;
    }
    if (!self->dev_.shared_fd && drm_set_master(self->dev_.fd) < 0) {
        printf("[ERR] compositor: failed to re-acquire DRM master on %s: %s\n", self->name_,
               strerror(errno));
        return false;
    }
    self->in_frame_ = false;
    self->flip_pending_ = false;
    self->flip_completed_ = false;
    self->pending_cookie_ = 0;

    if (self->front_bo_) {
        uint32_t fb_id = 0;
        if (self->ensure_fb_for_bo(self->front_bo_, &fb_id) &&
            self->mgr_->mesa().drm_mode_set_crtc(self->dev_.fd, self->dev_.crtc_id, fb_id, 0, 0,
                                                 &self->dev_.connector_id, 1, &self->dev_.mode) ==
                0) {
            self->crtc_set_ = true;
            return true;
        }
    }
    return self->render_initial_frame();
}

SurfaceTexture GbmOutput::s_import_dmabuf(void *ctx, SurfaceTexture existing,
                                          const DmabufParams &params, BufferFormat *out_format) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || !self->mgr_ || !self->make_current()) {
        return nullptr;
    }
    return self->mgr_->renderer().import_dmabuf(existing, params, out_format);
}

bool GbmOutput::s_needs_full_repaint(void *ctx) {
    auto *self = static_cast<GbmOutput *>(ctx);
    if (!self->initialized_ || !self->mgr_ || self->egl_surf_ == EGL_NO_SURFACE) {
        return false;
    }
    if (!self->mgr_->has_buffer_age()) {
        return true;
    }
    EGLint age = 0;
    if (self->mgr_->mesa().egl_query_surface(self->mgr_->egl_display(), self->egl_surf_,
                                             EGL_BUFFER_AGE_EXT, &age) != EGL_TRUE) {
        return true;
    }
    return age != 2;
}

Output GbmOutput::output() {
    static const OutputBackend ops = {
        &GbmOutput::s_begin_frame,
        &GbmOutput::s_clear,
        &GbmOutput::s_fill_rect,
        &GbmOutput::s_upload_shm,
        &GbmOutput::s_destroy_texture,
        &GbmOutput::s_blit_texture,
        &GbmOutput::s_blit_texture_scaled,
        &GbmOutput::s_draw_cursor,
        &GbmOutput::s_present,
        &GbmOutput::s_handle_page_flip,
        &GbmOutput::s_handle_hotplug,
        &GbmOutput::s_drm_fd,
        &GbmOutput::s_hotplug_fd,
        &GbmOutput::s_info,
        &GbmOutput::s_attach_cursor,
        &GbmOutput::s_detach_cursor,
        &GbmOutput::s_suspend,
        &GbmOutput::s_resume,
        &GbmOutput::s_import_dmabuf,
        &GbmOutput::s_needs_full_repaint,
    };
    return Output(&ops, this);
}

GbmOutputManager::GbmOutputManager()
    : gbm_dev_(nullptr),
      egl_dpy_(EGL_NO_DISPLAY),
      egl_cfg_(nullptr),
      egl_ctx_(EGL_NO_CONTEXT),
      has_buffer_age_(false),
      has_dmabuf_import_(false),
      count_(0),
      drm_fd_(-1),
      hotplug_fd_(-1) {
    memset(renderer_name_, 0, sizeof(renderer_name_));
    memset(init_x_, 0, sizeof(init_x_));
    memset(init_y_, 0, sizeof(init_y_));
    for (size_t i = 0; i < DRM_MAX_OUTPUTS; i++) {
        init_scale_120_[i] = 120u;
    }
    memset(hotplug_pending_, 0, sizeof(hotplug_pending_));
}

GbmOutputManager::~GbmOutputManager() {
    destroy();
}

bool GbmOutputManager::init(const char *dev_path, const char *default_mode,
                            const OutputModeSpec *specs, size_t spec_count,
                            const char *mesa_lib_dir) {
    destroy();

    if (!mesa_.load(mesa_lib_dir)) {
        return false;
    }

    const char *path = (dev_path && dev_path[0]) ? dev_path : DRM_DEFAULT_DEVICE;
    struct drm_device devs[DRM_MAX_OUTPUTS];
    size_t found = 0;
    if (drm_open_all(path, devs, DRM_MAX_OUTPUTS, &found) < 0 || found == 0) {
        mesa_.unload();
        return false;
    }

    drm_fd_ = devs[0].fd;
    devs[0].shared_fd = 1; /* GbmOutputManager closes drm_fd_ after gbm_device_destroy() */
    gbm_dev_ = mesa_.gbm_create_device(drm_fd_);
    if (!gbm_dev_) {
        devs[0].shared_fd = 0;
        drm_close_all(devs, found);
        drm_fd_ = -1;
        mesa_.unload();
        return false;
    }

    if (mesa_.egl_get_platform_display_ext) {
        egl_dpy_ = mesa_.egl_get_platform_display_ext(KHR_PLATFORM_GBM, gbm_dev_, nullptr);
    } else {
        egl_dpy_ = mesa_.egl_get_display(reinterpret_cast<EGLNativeDisplayType>(gbm_dev_));
    }
    if (egl_dpy_ == EGL_NO_DISPLAY || mesa_.egl_initialize(egl_dpy_, nullptr, nullptr) != EGL_TRUE) {
        drm_close_all(devs, found);
        destroy();
        return false;
    }

    if (mesa_.egl_bind_api(EGL_OPENGL_ES_API) != EGL_TRUE) {
        drm_close_all(devs, found);
        destroy();
        return false;
    }

    static const EGLint cfg_attribs[] = {
        EGL_SURFACE_TYPE,
        EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE,
        EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,
        8,
        EGL_GREEN_SIZE,
        8,
        EGL_BLUE_SIZE,
        8,
        EGL_ALPHA_SIZE,
        0,
        EGL_NONE,
    };
    EGLConfig cfgs[128];
    EGLint num_cfgs = 0;
    if (mesa_.egl_choose_config(egl_dpy_, cfg_attribs, cfgs, 128, &num_cfgs) != EGL_TRUE ||
        num_cfgs <= 0) {
        drm_close_all(devs, found);
        destroy();
        return false;
    }

    for (EGLint c = 0; c < num_cfgs; c++) {
        EGLint vis = 0;
        if (mesa_.egl_get_config_attrib(egl_dpy_, cfgs[c], EGL_NATIVE_VISUAL_ID, &vis) ==
                EGL_TRUE &&
            static_cast<uint32_t>(vis) == GBM_FORMAT_XRGB8888) {
            egl_cfg_ = cfgs[c];
            break;
        }
    }
    if (!egl_cfg_) {
        drm_close_all(devs, found);
        destroy();
        return false;
    }

    static const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    egl_ctx_ = mesa_.egl_create_context(egl_dpy_, egl_cfg_, EGL_NO_CONTEXT, ctx_attribs);
    if (egl_ctx_ == EGL_NO_CONTEXT) {
        drm_close_all(devs, found);
        destroy();
        return false;
    }

    mesa_.resolve_extensions();
    const char *egl_exts = mesa_.egl_query_string(egl_dpy_, EGL_EXTENSIONS);
    has_buffer_age_ = has_extension(egl_exts, "EGL_EXT_buffer_age");
    has_dmabuf_import_ =
        has_extension(egl_exts, "EGL_EXT_image_dma_buf_import") &&
        has_extension(egl_exts, "EGL_KHR_image_base") &&
        mesa_.egl_create_image_khr != nullptr && mesa_.egl_destroy_image_khr != nullptr &&
        mesa_.gl_egl_image_target_texture_2d != nullptr;

    hotplug_fd_ = drm_open_hotplug_socket();

    int32_t next_x = 0;
    size_t created = 0;
    for (size_t i = 0; i < found; i++) {
        char cname[32];
        snprintf(cname, sizeof(cname), "%s-%u", drm_connector_type_name(devs[i].connector_type),
                 devs[i].connector_type_id);

        const char *mode_str = nullptr;
        bool has_pos = false;
        int32_t spec_x = 0;
        int32_t spec_y = 0;
        uint32_t scale_120 = 120u;
        for (size_t s = 0; s < spec_count; s++) {
            bool matches =
                (specs[s].name[0] != '\0') ? (strcmp(specs[s].name, cname) == 0) : (i == 0);
            if (!matches) {
                continue;
            }
            if (specs[s].mode_str[0] != '\0') {
                mode_str = specs[s].mode_str;
            }
            if (specs[s].has_pos) {
                has_pos = true;
                spec_x = specs[s].x;
                spec_y = specs[s].y;
            }
            if (specs[s].scale_120 >= 120u) {
                scale_120 = specs[s].scale_120;
            }
        }
        if (!mode_str && i == 0 && default_mode && default_mode[0] != '\0') {
            mode_str = default_mode;
        }

        if (!outputs_[created].init_managed(devs[i], mode_str, this, hotplug_fd_)) {
            for (size_t r = i + 1; r < found; r++) {
                drm_close(&devs[r]);
            }
            count_ = created;
            destroy();
            return false;
        }

        if (created == 0) {
            const GLubyte *ren_u = mesa_.gl.get_string(GL_RENDERER);
            if (ren_u) {
                snprintf(renderer_name_, sizeof(renderer_name_), "%s",
                         reinterpret_cast<const char *>(ren_u));
            }
        }

        OutputInfo info = outputs_[created].output().info();
        init_scale_120_[created] = scale_120;
        int32_t log_w =
            static_cast<int32_t>((static_cast<int64_t>(info.width) * 120 + scale_120 / 2) /
                                 scale_120);
        if (log_w < 1) {
            log_w = 1;
        }
        if (has_pos) {
            init_x_[created] = spec_x;
            init_y_[created] = spec_y;
        } else {
            init_x_[created] = next_x;
            init_y_[created] = 0;
        }
        int32_t right_edge = init_x_[created] + log_w;
        if (right_edge > next_x) {
            next_x = right_edge;
        }
        created++;
    }

    count_ = created;
    return count_ > 0;
}

void GbmOutputManager::destroy() {
    for (size_t i = count_; i > 0; i--) {
        outputs_[i - 1].destroy();
    }
    count_ = 0;
    if (hotplug_fd_ >= 0) {
        close(hotplug_fd_);
        hotplug_fd_ = -1;
    }
    memset(hotplug_pending_, 0, sizeof(hotplug_pending_));

    renderer_.destroy();
    if (egl_dpy_ != EGL_NO_DISPLAY) {
        mesa_.egl_make_current(egl_dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (egl_ctx_ != EGL_NO_CONTEXT) {
            mesa_.egl_destroy_context(egl_dpy_, egl_ctx_);
            egl_ctx_ = EGL_NO_CONTEXT;
        }
        mesa_.egl_terminate(egl_dpy_);
        egl_dpy_ = EGL_NO_DISPLAY;
    }
    egl_cfg_ = nullptr;
    if (gbm_dev_) {
        mesa_.gbm_device_destroy(gbm_dev_);
        gbm_dev_ = nullptr;
    }
    if (drm_fd_ >= 0) {
        close(drm_fd_);
        drm_fd_ = -1;
    }
    has_buffer_age_ = false;
    has_dmabuf_import_ = false;
    renderer_name_[0] = '\0';
    mesa_.unload();
}

Output GbmOutputManager::output(size_t index) {
    if (index >= count_) {
        return Output();
    }
    return outputs_[index].output();
}

void GbmOutputManager::pump_flip_events() {
    if (drm_fd_ < 0 || count_ == 0) {
        return;
    }
    struct drm_flip_event events[32];
    int n = drm_read_flip_events(drm_fd_, events, 32);
    for (int e = 0; e < n; e++) {
        for (size_t i = 0; i < count_; i++) {
            if (outputs_[i].initialized() &&
                ((events[e].user_data != 0 && events[e].user_data == outputs_[i].pending_cookie()) ||
                 (events[e].crtc_id != 0 && events[e].crtc_id == outputs_[i].crtc_id()))) {
                outputs_[i].mark_flip_completed(events[e]);
                break;
            }
        }
    }
}

bool GbmOutputManager::poll_hotplug(const GbmOutput *out) {
    if (hotplug_fd_ >= 0 && drm_poll_hotplug(hotplug_fd_) > 0) {
        for (size_t i = 0; i < count_; i++) {
            hotplug_pending_[i] = true;
        }
    }
    for (size_t i = 0; i < count_; i++) {
        if (&outputs_[i] == out) {
            if (hotplug_pending_[i]) {
                hotplug_pending_[i] = false;
                return true;
            }
            return false;
        }
    }
    return false;
}

} // namespace comp

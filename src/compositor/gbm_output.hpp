#ifndef WINLINUX_COMPOSITOR_GBM_OUTPUT_HPP
#define WINLINUX_COMPOSITOR_GBM_OUTPUT_HPP

#include "drm.h"
#include "drm_output.hpp"
#include "output.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <gbm.h>
#include <stddef.h>
#include <stdint.h>

namespace comp {

/* Minimal GLES2 function table so GlRenderer can run against libGLESv2.so.2 or mock tests. */
struct GlDispatch {
    void (*viewport)(GLint x, GLint y, GLsizei w, GLsizei h);
    void (*scissor)(GLint x, GLint y, GLsizei w, GLsizei h);
    void (*enable)(GLenum cap);
    void (*disable)(GLenum cap);
    void (*clear_color)(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
    void (*clear)(GLbitfield mask);
    void (*blend_func)(GLenum sfactor, GLenum dfactor);
    GLuint (*create_shader)(GLenum type);
    void (*shader_source)(GLuint shader, GLsizei count, const GLchar *const *str,
                          const GLint *len);
    void (*compile_shader)(GLuint shader);
    void (*get_shaderiv)(GLuint shader, GLenum pname, GLint *params);
    void (*delete_shader)(GLuint shader);
    GLuint (*create_program)(void);
    void (*attach_shader)(GLuint prog, GLuint shader);
    void (*link_program)(GLuint prog);
    void (*get_programiv)(GLuint prog, GLenum pname, GLint *params);
    void (*delete_program)(GLuint prog);
    void (*use_program)(GLuint prog);
    GLint (*get_uniform_location)(GLuint prog, const GLchar *name);
    GLint (*get_attrib_location)(GLuint prog, const GLchar *name);
    void (*uniform1i)(GLint loc, GLint v0);
    void (*uniform1f)(GLint loc, GLfloat v0);
    void (*uniform2f)(GLint loc, GLfloat v0, GLfloat v1);
    void (*uniform4f)(GLint loc, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3);
    void (*vertex_attrib_pointer)(GLuint idx, GLint size, GLenum type, GLboolean norm,
                                  GLsizei stride, const void *ptr);
    void (*enable_vertex_attrib_array)(GLuint idx);
    void (*disable_vertex_attrib_array)(GLuint idx);
    void (*draw_arrays)(GLenum mode, GLint first, GLsizei count);
    void (*gen_textures)(GLsizei n, GLuint *textures);
    void (*delete_textures)(GLsizei n, const GLuint *textures);
    void (*bind_texture)(GLenum target, GLuint tex);
    void (*tex_parameteri)(GLenum target, GLenum pname, GLint param);
    void (*pixel_storei)(GLenum pname, GLint param);
    void (*tex_image_2d)(GLenum target, GLint level, GLint internalformat, GLsizei width,
                         GLsizei height, GLint border, GLenum format, GLenum type,
                         const void *pixels);
    void (*tex_sub_image_2d)(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                             GLsizei width, GLsizei height, GLenum format, GLenum type,
                             const void *pixels);
    void (*active_texture)(GLenum tex);
    const GLubyte *(*get_string)(GLenum name);
    void (*finish)(void);
};

/* Dynamically loaded Mesa/DRM/GBM/EGL/GLES2 symbols (loaded via dlopen, ADR 0016). */
struct MesaApi {
    void *drm_lib;
    void *gbm_lib;
    void *egl_lib;
    void *gles_lib;

    /* libdrm */
    int (*drm_mode_add_fb)(int fd, uint32_t width, uint32_t height, uint8_t depth, uint8_t bpp,
                           uint32_t pitch, uint32_t bo_handle, uint32_t *buf_id);
    int (*drm_mode_add_fb2)(int fd, uint32_t width, uint32_t height, uint32_t pixel_format,
                            const uint32_t bo_handles[4], const uint32_t pitches[4],
                            const uint32_t offsets[4], uint32_t *buf_id, uint32_t flags);
    int (*drm_mode_rm_fb)(int fd, uint32_t buffer_id);
    int (*drm_mode_set_crtc)(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y,
                             uint32_t *connectors, int count, void *mode);
    int (*drm_mode_page_flip)(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags,
                              void *user_data);

    /* libgbm */
    struct gbm_device *(*gbm_create_device)(int fd);
    void (*gbm_device_destroy)(struct gbm_device *gbm);
    struct gbm_surface *(*gbm_surface_create)(struct gbm_device *gbm, uint32_t width,
                                              uint32_t height, uint32_t format, uint32_t flags);
    void (*gbm_surface_destroy)(struct gbm_surface *surface);
    struct gbm_bo *(*gbm_surface_lock_front_buffer)(struct gbm_surface *surface);
    void (*gbm_surface_release_buffer)(struct gbm_surface *surface, struct gbm_bo *bo);
    uint32_t (*gbm_bo_get_width)(struct gbm_bo *bo);
    uint32_t (*gbm_bo_get_height)(struct gbm_bo *bo);
    uint32_t (*gbm_bo_get_stride)(struct gbm_bo *bo);
    union gbm_bo_handle (*gbm_bo_get_handle)(struct gbm_bo *bo);
    void *(*gbm_bo_get_user_data)(struct gbm_bo *bo);
    void (*gbm_bo_set_user_data)(struct gbm_bo *bo, void *data,
                                 void (*destroy_user_data)(struct gbm_bo *, void *));

    /* libEGL */
    void (*(*egl_get_proc_address)(const char *procname))(void);
    EGLDisplay (*egl_get_display)(EGLNativeDisplayType display_id);
    EGLBoolean (*egl_initialize)(EGLDisplay dpy, EGLint *major, EGLint *minor);
    EGLBoolean (*egl_terminate)(EGLDisplay dpy);
    EGLBoolean (*egl_bind_api)(EGLenum api);
    EGLBoolean (*egl_choose_config)(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs,
                                    EGLint config_size, EGLint *num_config);
    EGLBoolean (*egl_get_config_attrib)(EGLDisplay dpy, EGLConfig config, EGLint attribute,
                                        EGLint *value);
    EGLContext (*egl_create_context)(EGLDisplay dpy, EGLConfig config, EGLContext share_context,
                                     const EGLint *attrib_list);
    EGLBoolean (*egl_destroy_context)(EGLDisplay dpy, EGLContext ctx);
    EGLSurface (*egl_create_window_surface)(EGLDisplay dpy, EGLConfig config,
                                            EGLNativeWindowType win, const EGLint *attrib_list);
    EGLBoolean (*egl_destroy_surface)(EGLDisplay dpy, EGLSurface surface);
    EGLBoolean (*egl_make_current)(EGLDisplay dpy, EGLSurface draw, EGLSurface read,
                                   EGLContext ctx);
    EGLBoolean (*egl_swap_buffers)(EGLDisplay dpy, EGLSurface surface);
    EGLBoolean (*egl_swap_interval)(EGLDisplay dpy, EGLint interval);
    EGLBoolean (*egl_query_surface)(EGLDisplay dpy, EGLSurface surface, EGLint attribute,
                                    EGLint *value);
    const char *(*egl_query_string)(EGLDisplay dpy, EGLint name);
    EGLint (*egl_get_error)(void);

    /* Optional EGL extensions (resolved via eglGetProcAddress after eglInitialize) */
    PFNEGLGETPLATFORMDISPLAYEXTPROC egl_get_platform_display_ext;
    PFNEGLCREATEIMAGEKHRPROC egl_create_image_khr;
    PFNEGLDESTROYIMAGEKHRPROC egl_destroy_image_khr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC gl_egl_image_target_texture_2d;

    GlDispatch gl;

    MesaApi();
    ~MesaApi();
    bool load(const char *lib_dir = nullptr);
    void resolve_extensions();
    void unload();
};

struct GlTexture {
    GLuint id;
    int32_t width;
    int32_t height;
    BufferFormat format;
    bool swap_rb; /* true for SHM GL_RGBA uploads of BGRA bytes; false for dmabuf EGLImage */
    EGLImageKHR egl_image;
};

/* GLES2 quad/texture compositor shared across all outputs on one EGL context. */
class GlRenderer {
  public:
    GlRenderer();
    ~GlRenderer();

    bool init(const GlDispatch *gl, const MesaApi *mesa_for_dmabuf = nullptr,
              EGLDisplay egl_dpy = EGL_NO_DISPLAY);
    void destroy();

    bool initialized() const { return initialized_; }

    void begin_frame(int32_t fb_w, int32_t fb_h);
    void clear(gfx::Color color);
    void fill_rect(gfx::Rect rect, gfx::Color color);
    SurfaceTexture upload_shm(SurfaceTexture existing, const void *pixels, int32_t width,
                              int32_t height, uint32_t stride_bytes, BufferFormat format,
                              const gfx::Rect *damage);
    SurfaceTexture import_dmabuf(SurfaceTexture existing, const DmabufParams &params,
                                 BufferFormat *out_format);
    void destroy_texture(SurfaceTexture tex);
    void blit_texture(SurfaceTexture tex, int32_t dst_x, int32_t dst_y, const gfx::Rect *clip);
    void blit_texture_scaled(SurfaceTexture tex, gfx::Rect src_rect, gfx::Rect dst_rect,
                             const gfx::Rect *clip);
    void draw_cursor(const gfx::Cursor &cursor, const gfx::Rect *clip);

  private:
    bool compile_shaders();
    void set_scissor(const gfx::Rect *clip);

    const GlDispatch *gl_;
    const MesaApi *mesa_;
    EGLDisplay egl_dpy_;
    bool initialized_;
    int32_t fb_w_;
    int32_t fb_h_;

    GLuint solid_prog_;
    GLint solid_a_pos_;
    GLint solid_u_screen_;
    GLint solid_u_color_;

    GLuint tex_prog_;
    GLint tex_a_pos_;
    GLint tex_a_uv_;
    GLint tex_u_screen_;
    GLint tex_u_tex_;
    GLint tex_u_uv_min_;
    GLint tex_u_uv_max_;
    GLint tex_u_swap_rb_;
    GLint tex_u_force_opaque_;

    GLuint cursor_tex_;
    int32_t cursor_w_;
    int32_t cursor_h_;
    uint32_t cursor_pixels_[gfx::CURSOR_MAX_DIM * gfx::CURSOR_MAX_DIM];
    bool cursor_cached_;
};

class GbmOutputManager;

/* GPU-composited DRM/KMS + GBM + EGL + GLES2 output backend (ADR 0012 / 0016). */
class GbmOutput {
  public:
    GbmOutput();
    ~GbmOutput();

    GbmOutput(const GbmOutput &) = delete;
    GbmOutput &operator=(const GbmOutput &) = delete;

    bool init_managed(const struct drm_device &dev, const char *mode_spec, GbmOutputManager *mgr,
                      int hotplug_fd);
    void destroy();

    Output output();

    bool initialized() const { return initialized_; }
    const char *name() const { return name_; }
    uint32_t crtc_id() const { return dev_.crtc_id; }
    uint64_t pending_cookie() const { return pending_cookie_; }

    void mark_flip_completed(const struct drm_flip_event &ev);
    bool refresh_mode_from_hotplug();

  private:
    bool create_surfaces(uint32_t width, uint32_t height);
    void destroy_surfaces();
    bool make_current();
    bool ensure_fb_for_bo(struct gbm_bo *bo, uint32_t *out_fb_id);
    bool render_initial_frame();

    static bool s_begin_frame(void *ctx);
    static void s_clear(void *ctx, gfx::Color color);
    static void s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color);
    static SurfaceTexture s_upload_shm(void *ctx, SurfaceTexture existing, const void *pixels,
                                       int32_t width, int32_t height, uint32_t stride_bytes,
                                       BufferFormat format, const gfx::Rect *damage);
    static void s_destroy_texture(void *ctx, SurfaceTexture tex);
    static void s_blit_texture(void *ctx, SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                               const gfx::Rect *clip);
    static void s_blit_texture_scaled(void *ctx, SurfaceTexture tex, gfx::Rect src_rect,
                                      gfx::Rect dst_rect, const gfx::Rect *clip);
    static void s_draw_cursor(void *ctx, const gfx::Cursor &cursor, const gfx::Rect *clip);
    static bool s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                          bool *out_flip_pending);
    static bool s_handle_page_flip(void *ctx);
    static bool s_handle_hotplug(void *ctx);
    static int s_drm_fd(void *ctx);
    static int s_hotplug_fd(void *ctx);
    static OutputInfo s_info(void *ctx);
    static bool s_attach_cursor(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode);
    static void s_detach_cursor(void *ctx, gfx::Cursor *cursor);
    static void s_suspend(void *ctx);
    static bool s_resume(void *ctx);
    static SurfaceTexture s_import_dmabuf(void *ctx, SurfaceTexture existing,
                                          const DmabufParams &params, BufferFormat *out_format);
    static bool s_needs_full_repaint(void *ctx);

    struct drm_device dev_;
    GbmOutputManager *mgr_;
    int hotplug_fd_;
    struct gbm_surface *gbm_surf_;
    EGLSurface egl_surf_;
    struct gbm_bo *front_bo_;
    struct gbm_bo *pending_bo_;
    bool initialized_;
    bool in_frame_;
    bool flip_pending_;
    bool flip_completed_;
    bool hw_cursor_;
    bool crtc_set_;
    uint64_t flip_count_;
    uint64_t pending_cookie_;
    uint64_t next_cookie_;
    char name_[32];
};

/* Manages all connected DRM outputs with a shared GBM device, EGLDisplay, EGLContext, and GlRenderer. */
class GbmOutputManager {
  public:
    GbmOutputManager();
    ~GbmOutputManager();

    GbmOutputManager(const GbmOutputManager &) = delete;
    GbmOutputManager &operator=(const GbmOutputManager &) = delete;

    bool init(const char *dev_path, const char *default_mode, const OutputModeSpec *specs,
              size_t spec_count, const char *mesa_lib_dir = nullptr);
    void destroy();

    size_t count() const { return count_; }
    Output output(size_t index);
    int32_t initial_x(size_t index) const { return index < count_ ? init_x_[index] : 0; }
    int32_t initial_y(size_t index) const { return index < count_ ? init_y_[index] : 0; }
    uint32_t initial_scale_120(size_t index) const {
        return index < count_ ? init_scale_120_[index] : 120u;
    }
    const char *renderer_name() const { return renderer_name_; }
    bool has_dmabuf_import() const { return has_dmabuf_import_; }

    void pump_flip_events();
    bool poll_hotplug(const GbmOutput *out);

    MesaApi &mesa() { return mesa_; }
    GlRenderer &renderer() { return renderer_; }
    struct gbm_device *gbm_device() const { return gbm_dev_; }
    EGLDisplay egl_display() const { return egl_dpy_; }
    EGLConfig egl_config() const { return egl_cfg_; }
    EGLContext egl_context() const { return egl_ctx_; }
    bool has_buffer_age() const { return has_buffer_age_; }

  private:
    MesaApi mesa_;
    GlRenderer renderer_;
    struct gbm_device *gbm_dev_;
    EGLDisplay egl_dpy_;
    EGLConfig egl_cfg_;
    EGLContext egl_ctx_;
    bool has_buffer_age_;
    bool has_dmabuf_import_;
    char renderer_name_[64];

    GbmOutput outputs_[DRM_MAX_OUTPUTS];
    int32_t init_x_[DRM_MAX_OUTPUTS];
    int32_t init_y_[DRM_MAX_OUTPUTS];
    uint32_t init_scale_120_[DRM_MAX_OUTPUTS];
    size_t count_;
    int drm_fd_;
    int hotplug_fd_;
    bool hotplug_pending_[DRM_MAX_OUTPUTS];
};

} // namespace comp

#endif

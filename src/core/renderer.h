#pragma once
// Cairo renderer: draws VMobjects exactly the way Manim CE's Cairo camera does
// (frame 8 units tall, fill then stroke, stroke width * 0.01 units).
#include <cstdint>
#include <string>
#include <vector>

#include "mobject.h"

typedef struct _cairo_surface cairo_surface_t;

namespace mc {

// Manim's ThreeDCamera (ThreeDScene): orientation, perspective and the light the shaded mobjects are lit by.
struct Camera3D {
    bool on = false;  // false: an ordinary Scene, everything is drawn flat
    bool exponential_projection = false;  // SpecialThreeDScene: camera_config exponential_projection=True
    // ManimCpp option, NOT in Manim: cut curves and fills at a plane just in front of the camera. Manim does not clip;
    // its project_points throws what is behind the camera 10**6 units away, so lines that reach the camera are lost.
    bool near_clip = false;
    double phi = 0, theta = -PI / 2, gamma = 0, zoom = 1, focal_distance = 20;
    Vec3 frame_center{0, 0, 0};
    // Manim's Camera keeps its Cairo context (cache_cairo_context): the frame centre in the Cairo matrix is the one of the first
    // frame that drew a mobject, while project_points subtracts the current one. Not set: nothing was drawn yet (the current one).
    bool cairo_center_set = false;
    Vec3 cairo_center{0, 0, 0};
    Vec3 light_source{-7, -9, 10};
    bool should_apply_shading = true;  // self.camera.should_apply_shading = False: modified_rgbas leaves the colours
    // During a play: the first mobject of the scene (in scene order) that is animated, has updaters or is in the foreground.
    // It and everything after it is "moving": drawn over the static ones, each part sorted by depth on its own. null: one sort.
    const VMobject* moving_from = nullptr;
    // During a play in a flat scene: the family members as they are drawn, when that is not the plain sort by z_index. Empty: plain.
    std::vector<const VMobject*> order;
    // MovingCameraScene: the picture shows what is inside the frame mobject (self.camera.frame)
    bool moving = false;
    Vec3 moving_center{0, 0, 0};
    double moving_width = 0, moving_height = 0;
    // self.camera.background_color = ... after something was played: the colour from then on
    bool has_background = false;
    Color background{0, 0, 0, 1};
    // ZoomedScene, during a play that moves neither camera frame: the zoomed camera is given the moving mobjects only (the
    // others are in the static picture, which it does not have): the scene's mobjects from this one on. null: all of them.
    const VMobject* seen_from = nullptr;
    Vec3 rotate(const Vec3& p) const;        // ThreeDCamera's rotation matrix applied to a point
    Vec3 project(const Vec3& p) const;       // ThreeDCamera.project_points; z is the depth (towards the viewer)
};

struct CameraConfig {
    int pixel_width = 1920;
    int pixel_height = 1080;
    double frame_height = 8.0;
    Color background{0, 0, 0, 1};
    Vec3 frame_center{0, 0, 0};
    Camera3D view;
    double fixed_width = 0;  // config.frame_width; 0 = as wide as the height and the pixels say
    double frame_width() const { return fixed_width > 0 ? fixed_width : frame_height * pixel_width / (double)pixel_height; }
};

class Frame {
public:
    Frame(int w, int h);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    int width() const { return w_; }
    int height() const { return h_; }
    // BGRA (premultiplied) on little-endian machines; stride = width*4
    const uint8_t* data() const;
    uint8_t* mutable_data();
    void mark_dirty();  // call after writing through mutable_data()
    int stride() const;
    bool write_png(const std::string& path) const;
    cairo_surface_t* surface() const { return surf_; }

private:
    int w_, h_;
    cairo_surface_t* surf_;
};

void render_mobjects(Frame& frame, const std::vector<MobPtr>& mobjects, const CameraConfig& cam);

// The frame of a zoomed camera, stretched to the shape of the picture that camera takes (as Manim's capture does)
void fit_zoomed_frame(VMobject& frame, int pixel_width, int pixel_height);

// Drawing in layers (the fast render: what did not change since the last frame is drawn once and kept as a picture).
// What render_mobjects draws for a flat scene, in order: each mobject with a fingerprint of everything its pixels depend on
// (points, colours, widths...; not the camera) and a rough measure of the work it is. Entries with the same fingerprints in
// the same order give the same pixels. Empty when the scene cannot be drawn in layers (a 3D camera, a zoomed display).
struct DrawEntry { const VMobject* mobject; uint64_t look; uint32_t weight; };
std::vector<DrawEntry> draw_entries(const std::vector<MobPtr>& mobjects, const CameraConfig& cam);
// render_mobjects for the entries [first, last) of that order only. With `under` (the rows of a frame of this size, as
// Frame::data gives them) the picture starts from those pixels instead of the background colour: render_layer(0, k) kept
// and then render_layer(k, all, under = it) is pixel for pixel render_mobjects.
void render_layer(Frame& frame, const std::vector<MobPtr>& mobjects, const CameraConfig& cam, size_t first, size_t last, const uint8_t* under);

}  // namespace mc

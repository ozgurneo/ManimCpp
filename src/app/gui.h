#pragma once
#include <string>

namespace mc {

struct GuiOptions {
    std::string project_path;
    std::string screenshot_path;  // if set: render a few frames, save a screenshot, exit
    int width = 1600, height = 960;
    double time = 0;             // (testing) start time
    std::string select;          // (testing) object id, or "step:anim"
    std::string window;          // (testing) open a window: python, sync, render, trackers
    std::string folder;          // the folder the Explorer shows (also: a folder given instead of a project)
    std::string drop;             // (testing) a path handled as if it had been dropped onto the window
    std::string render_cache;    // (testing) render the playback cache before the screenshot: "on", "play" (then play), "edit" (then change step 3)
    bool links = false;          // (testing) "Labels & links" on
    bool follow = false;         // "Follow file" on: the file is read again when it is saved, the editor is locked
    bool player = false;         // start as the mini player (also --window player)
    std::string guide;         // (testing) show the position guide of "owner.parameter", e.g. shift.vector or Square.position
};

int run_gui(const GuiOptions& opt);

}  // namespace mc

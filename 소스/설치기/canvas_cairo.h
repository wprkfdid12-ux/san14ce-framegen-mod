// 리눅스에서 설치기 화면을 그림으로 뽑는 그리기 도구 (Cairo) — 윈도우 GDI+ 판과 같은 함수
#pragma once
#include "ui.h"
#include <cairo.h>
#include <cmath>

namespace fg {
struct CairoCanvas : Canvas {
    cairo_t *cr; float K; cairo_surface_t *img[2] = {nullptr, nullptr};
    CairoCanvas(cairo_t *c, float k, const char *heroPng, const char *titlePng) : cr(c), K(k) {
        img[0] = cairo_image_surface_create_from_png(heroPng); img[1] = cairo_image_surface_create_from_png(titlePng);
        cairo_scale(cr, K, K);
    }
    ~CairoCanvas() { for (auto s : img) if (s) cairo_surface_destroy(s); }
    void rgba(Col c) { cairo_set_source_rgba(cr, c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0); }
    void path(Rc r, float rad) {
        if (rad <= 0) { cairo_rectangle(cr, r.x, r.y, r.w, r.h); return; }
        cairo_new_sub_path(cr);
        cairo_arc(cr, r.x + r.w - rad, r.y + rad, rad, -M_PI / 2, 0); cairo_arc(cr, r.x + r.w - rad, r.y + r.h - rad, rad, 0, M_PI / 2);
        cairo_arc(cr, r.x + rad, r.y + r.h - rad, rad, M_PI / 2, M_PI); cairo_arc(cr, r.x + rad, r.y + rad, rad, M_PI, 3 * M_PI / 2); cairo_close_path(cr);
    }
    void fill(Rc r, Col c) override { rgba(c); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr); }
    void round(Rc r, float rad, Col f, Col s, float sw) override {
        if (f.a) { rgba(f); path(r, rad); cairo_fill(cr); }
        if (s.a && sw > 0) { rgba(s); cairo_set_line_width(cr, sw); path(Rc{r.x + sw / 2, r.y + sw / 2, r.w - sw, r.h - sw}, rad); cairo_stroke(cr); }
    }
    void grad(Rc r, Col a, Col b, bool v, float rad) override {
        cairo_pattern_t *p = v ? cairo_pattern_create_linear(0, r.y, 0, r.y + r.h) : cairo_pattern_create_linear(r.x, 0, r.x + r.w, 0);
        cairo_pattern_add_color_stop_rgba(p, 0, a.r / 255.0, a.g / 255.0, a.b / 255.0, a.a / 255.0);
        cairo_pattern_add_color_stop_rgba(p, 1, b.r / 255.0, b.g / 255.0, b.b / 255.0, b.a / 255.0);
        cairo_set_source(cr, p); path(r, rad); cairo_fill(cr); cairo_pattern_destroy(p);
    }
    void glow(float cx, float cy, float rx, float ry, Col c) override {
        cairo_save(cr); cairo_translate(cr, cx, cy); cairo_scale(cr, 1, ry / rx);
        cairo_pattern_t *p = cairo_pattern_create_radial(0, 0, 0, 0, 0, rx);
        cairo_pattern_add_color_stop_rgba(p, 0, c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0);
        cairo_pattern_add_color_stop_rgba(p, 1, c.r / 255.0, c.g / 255.0, c.b / 255.0, 0);
        cairo_set_source(cr, p); cairo_arc(cr, 0, 0, rx, 0, 2 * M_PI); cairo_fill(cr); cairo_pattern_destroy(p); cairo_restore(cr);
    }
    void line(float x1, float y1, float x2, float y2, Col c, float w) override { rgba(c); cairo_set_line_width(cr, w); cairo_move_to(cr, x1, y1); cairo_line_to(cr, x2, y2); cairo_stroke(cr); }
    void dot(float cx, float cy, float r, Col c) override { rgba(c); cairo_arc(cr, cx, cy, r, 0, 2 * M_PI); cairo_fill(cr); }
    void image(int id, Rc d, float a) override {
        cairo_surface_t *s = img[id]; if (!s || cairo_surface_status(s)) return;
        float iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
        cairo_save(cr); cairo_rectangle(cr, d.x, d.y, d.w, d.h); cairo_clip(cr);
        float sc = id == 0 ? std::max(d.w / iw, d.h / ih) : std::min(d.w / iw, d.h / ih);
        float ox = id == 0 ? d.x + (d.w - iw * sc) / 2 : d.x, oy = id == 0 ? d.y + (d.h - ih * sc) * 0.38f : d.y + (d.h - ih * sc) / 2;
        cairo_translate(cr, ox, oy); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, s, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint_with_alpha(cr, a); cairo_restore(cr);
    }
    void font(Fnt f) {
        const char *fam = f.face == 1 ? "Noto Serif CJK KR" : f.face == 2 ? "Noto Sans Mono CJK KR" : "Noto Sans CJK KR";
        cairo_select_font_face(cr, fam, CAIRO_FONT_SLANT_NORMAL, f.bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, f.px);
    }
    void text(const std::string &s, Fnt f, Col c, float x, float y) override {
        if (s.empty()) return; font(f); rgba(c); cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
        float lh = th(f); cairo_move_to(cr, x, y + (lh - (fe.ascent + fe.descent)) / 2 + fe.ascent); cairo_show_text(cr, s.c_str());
    }
    float tw(const std::string &s, Fnt f) override { if (s.empty()) return 0; font(f); cairo_text_extents_t te; cairo_text_extents(cr, s.c_str(), &te); return te.x_advance; }
    float th(Fnt f) override { return f.px * 1.33f; }
    void clip(Rc r) override { cairo_save(cr); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_clip(cr); }
    void unclip() override { cairo_restore(cr); }
    void rot(float cx, float cy, float deg) override { cairo_save(cr); cairo_translate(cr, cx, cy); cairo_rotate(cr, deg * M_PI / 180); cairo_translate(cr, -cx, -cy); }
    void unrot() override { cairo_restore(cr); }
};
}  // namespace fg

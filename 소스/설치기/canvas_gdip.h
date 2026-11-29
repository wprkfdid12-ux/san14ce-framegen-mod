// 윈도우 그리기 도구 (GDI+) — 리눅스 CairoCanvas 와 같은 함수
#pragma once
#include "ui.h"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <cmath>

namespace fg {
inline std::wstring W8(const std::string &s) { if (s.empty()) return L""; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w; }

struct GdipRes {   // 한 번만 만드는 것 (글꼴·그림)
    Gdiplus::FontFamily *fam[3] = {nullptr, nullptr, nullptr};
    Gdiplus::Bitmap *img[2] = {nullptr, nullptr};
    std::map<long long, Gdiplus::Font *> fonts;
    static Gdiplus::Bitmap *FromMem(const void *d, size_t n) {
        IStream *s = SHCreateMemStream((const BYTE *)d, (UINT)n); if (!s) return nullptr;
        Gdiplus::Bitmap *b = Gdiplus::Bitmap::FromStream(s); s->Release();
        if (b && b->GetLastStatus() != Gdiplus::Ok) { delete b; return nullptr; } return b;
    }
    static Gdiplus::FontFamily *Fam(const wchar_t *a, const wchar_t *b, const wchar_t *c) {
        for (const wchar_t *n : {a, b, c}) { if (!n) continue; auto *f = new Gdiplus::FontFamily(n); if (f->GetLastStatus() == Gdiplus::Ok) return f; delete f; }
        return new Gdiplus::FontFamily(L"Arial");
    }
    void Init(const void *hero, size_t hn, const void *title, size_t tn) {
        fam[0] = Fam(L"Malgun Gothic", L"맑은 고딕", L"Gulim");
        fam[1] = Fam(L"Batang", L"바탕", L"Malgun Gothic");
        fam[2] = Fam(L"GulimChe", L"굴림체", L"Malgun Gothic");
        img[0] = FromMem(hero, hn); img[1] = FromMem(title, tn);
    }
    Gdiplus::Font *Get(Fnt f) {
        long long key = ((long long)(f.px * 100) << 8) | (f.bold ? 4 : 0) | f.face;
        auto it = fonts.find(key); if (it != fonts.end()) return it->second;
        int st = f.bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular;
        if (!fam[f.face]->IsStyleAvailable(st)) st = Gdiplus::FontStyleRegular;
        auto *ft = new Gdiplus::Font(fam[f.face], f.px, st, Gdiplus::UnitPixel);
        fonts[key] = ft; return ft;
    }
};

struct GdipCanvas : Canvas {
    Gdiplus::Graphics &g; GdipRes &R; float K;
    std::vector<Gdiplus::GraphicsState> st;
    Gdiplus::StringFormat fmt;
    GdipCanvas(Gdiplus::Graphics &gr, GdipRes &r, float k) : g(gr), R(r), K(k), fmt(Gdiplus::StringFormat::GenericTypographic()) {
        fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        g.ScaleTransform(K, K);
    }
    static Gdiplus::Color GC(Col c) { return Gdiplus::Color(c.a, c.r, c.g, c.b); }
    static void Path(Gdiplus::GraphicsPath &p, Rc r, float rad) {
        if (rad <= 0) { p.AddRectangle(Gdiplus::RectF(r.x, r.y, r.w, r.h)); return; }
        float d = rad * 2;
        p.AddArc(r.x, r.y, d, d, 180, 90); p.AddArc(r.x + r.w - d, r.y, d, d, 270, 90);
        p.AddArc(r.x + r.w - d, r.y + r.h - d, d, d, 0, 90); p.AddArc(r.x, r.y + r.h - d, d, d, 90, 90); p.CloseFigure();
    }
    void fill(Rc r, Col c) override { Gdiplus::SolidBrush b(GC(c)); g.FillRectangle(&b, r.x, r.y, r.w, r.h); }
    void round(Rc r, float rad, Col f, Col s, float sw) override {
        if (f.a) { Gdiplus::SolidBrush b(GC(f)); Gdiplus::GraphicsPath p; Path(p, r, rad); g.FillPath(&b, &p); }
        if (s.a && sw > 0) { Gdiplus::Pen pen(GC(s), sw); Gdiplus::GraphicsPath p; Path(p, Rc{r.x + sw / 2, r.y + sw / 2, r.w - sw, r.h - sw}, rad); g.DrawPath(&pen, &p); }
    }
    void grad(Rc r, Col a, Col b, bool v, float rad) override {
        if (r.w <= 0 || r.h <= 0) return;
        Gdiplus::RectF gr(r.x - (v ? 0 : 0.5f), r.y - (v ? 0.5f : 0), r.w + (v ? 0 : 1), r.h + (v ? 1 : 0));
        Gdiplus::LinearGradientBrush br(gr, GC(a), GC(b), v ? Gdiplus::LinearGradientModeVertical : Gdiplus::LinearGradientModeHorizontal);
        br.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        Gdiplus::GraphicsPath p; Path(p, r, rad); g.FillPath(&br, &p);
    }
    void glow(float cx, float cy, float rx, float ry, Col c) override {
        Gdiplus::GraphicsPath p; p.AddEllipse(cx - rx, cy - ry, rx * 2, ry * 2);
        Gdiplus::PathGradientBrush br(&p); br.SetCenterColor(GC(c)); Gdiplus::Color sur(0, c.r, c.g, c.b); int n = 1; br.SetSurroundColors(&sur, &n);
        br.SetCenterPoint(Gdiplus::PointF(cx, cy)); g.FillPath(&br, &p);
    }
    void line(float x1, float y1, float x2, float y2, Col c, float w) override { Gdiplus::Pen p(GC(c), w); p.SetStartCap(Gdiplus::LineCapRound); p.SetEndCap(Gdiplus::LineCapRound); g.DrawLine(&p, x1, y1, x2, y2); }
    void dot(float cx, float cy, float r, Col c) override { Gdiplus::SolidBrush b(GC(c)); g.FillEllipse(&b, cx - r, cy - r, r * 2, r * 2); }
    void image(int id, Rc d, float a) override {
        Gdiplus::Bitmap *b = R.img[id]; if (!b) return;
        float iw = (float)b->GetWidth(), ih = (float)b->GetHeight();
        float sc = id == 0 ? std::max(d.w / iw, d.h / ih) : std::min(d.w / iw, d.h / ih);
        float w = iw * sc, h = ih * sc, ox = id == 0 ? d.x + (d.w - w) / 2 : d.x, oy = id == 0 ? d.y + (d.h - h) * 0.38f : d.y + (d.h - h) / 2;
        auto s = g.Save(); g.SetClip(Gdiplus::RectF(d.x, d.y, d.w, d.h), Gdiplus::CombineModeIntersect);
        Gdiplus::ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, a, 0}, {0, 0, 0, 0, 1}}};
        Gdiplus::ImageAttributes ia; ia.SetColorMatrix(&cm); ia.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        g.DrawImage(b, Gdiplus::RectF(ox, oy, w, h), 0, 0, iw, ih, Gdiplus::UnitPixel, &ia);
        g.Restore(s);
    }
    float th(Fnt f) override { return f.px * 1.33f; }
    void text(const std::string &s, Fnt f, Col c, float x, float y) override {
        if (s.empty()) return;
        std::wstring w = W8(s); Gdiplus::Font *ft = R.Get(f);
        int stl = ft->GetStyle(); Gdiplus::FontFamily ff; ft->GetFamily(&ff);
        float em = ff.GetEmHeight(stl), asc = ff.GetCellAscent(stl), des = ff.GetCellDescent(stl);
        float cellH = em > 0 ? f.px * (asc + des) / em : f.px * 1.2f;
        Gdiplus::SolidBrush b(GC(c));
        g.DrawString(w.c_str(), (INT)w.size(), ft, Gdiplus::PointF(x, y + (th(f) - cellH) / 2), &fmt, &b);
    }
    float tw(const std::string &s, Fnt f) override {
        if (s.empty()) return 0; std::wstring w = W8(s); Gdiplus::RectF out;
        g.MeasureString(w.c_str(), (INT)w.size(), R.Get(f), Gdiplus::PointF(0, 0), &fmt, &out); return out.Width;
    }
    void clip(Rc r) override { st.push_back(g.Save()); g.SetClip(Gdiplus::RectF(r.x, r.y, r.w, r.h), Gdiplus::CombineModeIntersect); }
    void unclip() override { if (!st.empty()) { g.Restore(st.back()); st.pop_back(); } }
    void rot(float cx, float cy, float deg) override { st.push_back(g.Save()); g.TranslateTransform(cx, cy); g.RotateTransform(deg); g.TranslateTransform(-cx, -cy); }
    void unrot() override { unclip(); }
};
}  // namespace fg

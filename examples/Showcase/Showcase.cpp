// A window full of windows, each drawing something different on its own thread.
// Click one to fill the app with it, and again to put it back.

#include "App.h"
#include "ZMainWin.h"
#include "ZWinBtn.h"
#include "ZWinGauge.h"
#include "ZWinList.h"
#include "ZWinMenu.h"
#include "ZWinRichDoc.h"
#include "ZWinSlider.h"
#include "ZWinText.h"
#include "ZDockSkin.h"
#include "ZFont.h"
#include "ZGUIStyle.h"
#include "ZMessageSystem.h"
#include "ZRasterizer.h"
#include "ZStringHelpers.h"
#include "ZTimer.h"
#include "Resources.h"
#include "zhelpers/Registry.h"
#include "zhelpers/ZColor.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <vector>

using namespace std;

namespace D = ZGUI::Dock;

const char* gpAppName = "ZAppFrameShowcase";

const double kPi = 3.14159265358979;
const int64_t kFrameMS = 16;

// What the controls change
static bool     gbAnimate = true;
static int64_t  gnSpeed = 100;      // percent
static int64_t  gnLines = 260;      // how many the line drawing keeps on screen

static uint32_t Hue(double fTurns, double fSaturation = 0.8, double fValue = 1.0, uint32_t nAlpha = 255)
{
    fTurns -= floor(fTurns);
    return (COL::AHSV_To_ARGB(255, (uint32_t)(fTurns * 1023), (uint32_t)(fSaturation * 1023), (uint32_t)(fValue * 1023)) & 0xffffff) | (nAlpha << 24);
}

static Z3D::Vec3f HueVec(double fTurns, double fSaturation = 0.8)
{
    const uint32_t c = Hue(fTurns, fSaturation);
    return Z3D::Vec3f(ARGB_R(c) / 255.0f, ARGB_G(c) / 255.0f, ARGB_B(c) / 255.0f);
}


// One window of the grid. Draw() is called on the window's own thread: 60 times a second when it is
// animated, and otherwise only when its size changes.
class Tile : public ZWin
{
public:
    Tile(const string& sCaption, const ZRect& rCells, bool bAnimated) : msCaption(sCaption), mrCells(rCells), mbAnimated(bAnimated)
    {
        msWinName = "tile_" + to_string(rCells.left) + to_string(rCells.top);
        mbAcceptsCursorMessages = true;
        mIdleSleepMS = 1000;
    }

    virtual void Draw(ZBuffer* pDest, double fSeconds) = 0;

    bool Process() override
    {
        if (!mbAnimated)
            return false;

        const int64_t nNow = gTimer.GetMSSinceEpoch();
        if (nNow < mnNextFrame)
        {
            mIdleSleepMS = mnNextFrame - nNow;
            return false;
        }

        const double fElapsed = min(0.1, (nNow - mnLastFrame) / 1000.0);
        mnLastFrame = nNow;
        mnNextFrame = nNow + kFrameMS;
        mIdleSleepMS = kFrameMS;
        if (!gbAnimate || !mbVisible)
            return false;

        mfSeconds += fElapsed * gnSpeed / 100.0;
        mbInvalid = true;
        return true;
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;

        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());

        const int64_t nStart = gTimer.GetUSSinceEpoch();
        Draw(mpSurface.get(), mfSeconds);
        const double fMS = (gTimer.GetUSSinceEpoch() - nStart) / 1000.0;
        mfDrawMS = mfDrawMS == 0 ? fMS : mfDrawMS * 0.95 + fMS * 0.05;

        ZGUI::Style style(gStyleImageCaption);
        style.fp.nScalePoints = max<int64_t>(650, (13 * 1000 + gM - 1) / gM);      // at least 13 pixels, on a small display
        style.pos = ZGUI::LB;
        style.pad.h = style.pad.v = (int32_t)gSpacer * 2;
        style.Font()->DrawTextParagraph(mpSurface.get(), msCaption, mAreaLocal, &style);

        if (!mbAnimated)
            return ZWin::Paint();

        // How long that took, changing no faster than it can be read
        const int64_t nNow = gTimer.GetMSSinceEpoch();
        if (nNow > mnNextTime)
        {
            mnNextTime = nNow + 500;
            Sprintf(msTime, "%.1f ms", mfDrawMS);
        }
        style.pos = ZGUI::RB;
        style.look.SetCol(0xffb0b0b0);
        style.Font()->DrawTextParagraph(mpSurface.get(), msTime, mAreaLocal, &style);

        return ZWin::Paint();
    }

    bool OnMouseDownL(int64_t, int64_t) override
    {
        gMessageSystem.Post(ZMessage("{expand;target=grid;tile=" + msWinName + "}"));
        return true;
    }

    const string    msCaption;
    const ZRect     mrCells;        // place in the grid

private:
    const bool      mbAnimated;
    double          mfSeconds = 20;
    double          mfDrawMS = 0;
    string          msTime;
    int64_t         mnLastFrame = 0;
    int64_t         mnNextFrame = 0;
    int64_t         mnNextTime = 0;
};


// Lines added into a floating point buffer, so where hundreds cross it glows instead of clipping. Each frame
// adds the new ones, takes away the oldest, then converts to pixels.
class LinesTile : public Tile
{
public:
    LinesTile(const ZRect& rCells) : Tile("Floating point accumulation", rCells, true) {}

    void Draw(ZBuffer* pDest, double fSeconds) override
    {
        const int64_t w = mAreaLocal.Width(), h = mAreaLocal.Height();
        const int64_t nHead = (int64_t)(fSeconds * 90);
        const int64_t nTail = nHead - gnLines;
        if (w != mnW || h != mnH || nHead - mnHead > gnLines)
        {
            mnW = w;
            mnH = h;
            mSums.assign(w * h * 3, 0.0f);
            mnHead = mnTail = nTail;
        }
        for (; mnHead < nHead; mnHead++)
            AddLine(mnHead, 1.0f);
        for (; mnTail < nTail; mnTail++)
            AddLine(mnTail, -1.0f);
        for (; mnTail > nTail; mnTail--)
            AddLine(mnTail - 1, 1.0f);

        const float* pSum = mSums.data();
        uint32_t* pPixel = pDest->GetPixels();
        for (int64_t i = 0; i < w * h; i++, pSum += 3)
        {
            const float r = max(pSum[0], 0.0f), g = max(pSum[1], 0.0f), b = max(pSum[2], 0.0f);
            pPixel[i] = ARGB(255, (uint32_t)(255 * r / (0.6f + r)), (uint32_t)(255 * g / (0.6f + g)), (uint32_t)(255 * b / (0.6f + b)));
        }
    }

private:
    // The same n always gives the same line, which is what lets it be taken away again.
    void AddLine(int64_t n, float fSign)
    {
        const double t = n * 0.0125;
        const double x1 = 0.5 + 0.46 * sin(t * 1.00) * cos(t * 0.31), y1 = 0.5 + 0.46 * sin(t * 1.27 + 1.0);
        const double x2 = 0.5 + 0.46 * sin(t * 0.83 + 2.1),           y2 = 0.5 + 0.46 * cos(t * 1.61) * cos(t * 0.17);
        const Z3D::Vec3f c(HueVec(t * 0.06, 0.85) * (mnH * 0.0004f * fSign));       // brighter when larger, as the lines are further apart

        Line(x1 * mnW, y1 * mnH, x2 * mnW, y2 * mnH, c);
        Line((1 - x1) * mnW, y1 * mnH, (1 - x2) * mnW, y2 * mnH, c);
    }

    // One step per pixel along the longer axis, shared between the two pixels it falls between.
    void Line(double x1, double y1, double x2, double y2, const Z3D::Vec3f& c)
    {
        const bool bSteep = fabs(y2 - y1) > fabs(x2 - x1);
        if (bSteep)
        {
            swap(x1, y1);
            swap(x2, y2);
        }
        if (x1 > x2)
        {
            swap(x1, x2);
            swap(y1, y2);
        }
        const int64_t nAcross = bSteep ? mnW : mnH;
        const int64_t nStepAlong = bSteep ? mnW : 1, nStepAcross = bSteep ? 1 : mnW;
        const double fSlope = (y2 - y1) / max(1.0, x2 - x1);
        for (int64_t i = (int64_t)x1; i < (int64_t)x2; i++)
        {
            const double y = y1 + (i - x1) * fSlope;
            const int64_t j = (int64_t)y;
            const float f = (float)(y - j);
            if (j < 0 || j + 1 >= nAcross)
                continue;
            float* p = &mSums[(i * nStepAlong + j * nStepAcross) * 3];
            float* q = p + nStepAcross * 3;
            for (uint8_t k = 0; k < 3; k++)
            {
                p[k] += c[k] * (1 - f);
                q[k] += c[k] * f;
            }
        }
    }

    vector<float>   mSums;
    int64_t         mnW = 0, mnH = 0;
    int64_t         mnHead = 0, mnTail = 0;
};


class SVGTile : public Tile
{
public:
    SVGTile(const ZRect& rCells) : Tile("SVG", rCells, false) {}

    // Rendered again at each new size, so it is as sharp full screen as it is in the grid.
    void Draw(ZBuffer* pDest, double) override
    {
        const int64_t w = mAreaLocal.Width(), h = mAreaLocal.Height();
        const int64_t nImageW = max(w, h * 8 / 5 + 1);      // cover the window; the drawing is 8 by 5
        ZBuffer image;
        image.Init(nImageW, nImageW * 5 / 8);               // an SVG is drawn at the size the buffer already has
        if (!image.LoadBuffer((string)gRegistry["apppath"] + "/res/landscape.svg"))
            return;
        const ZRect rImage(image.GetArea());
        ZRect rDest(rImage);
        rDest.Offset((w - rImage.Width()) / 2, (h - rImage.Height()) / 2);
        ZRect rClip(mAreaLocal);
        pDest->Blt(&image, rImage, rDest, &rClip);
    }
};


class PolygonsTile : public Tile
{
public:
    PolygonsTile(const ZRect& rCells) : Tile("Shaded polygons", rCells, true) {}

    void Draw(ZBuffer* pDest, double t) override
    {
        pDest->Fill(0xff101014);
        const double cx = mAreaLocal.Width() / 2.0, cy = mAreaLocal.Height() / 2.0;
        const double fSize = min(cx, cy) * 0.95;
        const int kPoints = 9;

        for (int ring = 0; ring < 5; ring++)
        {
            const double r = fSize * (1.0 - ring * 0.19);
            const double a = t * (ring % 2 ? -0.35 : 0.25) + ring;
            auto Corner = [&](double n, double fRadius, uint32_t c)
            {
                const double fAngle = a + n * 2 * kPi / kPoints;
                return ZColorVertex(cx + cos(fAngle) * fRadius, cy + sin(fAngle) * fRadius, c);
            };
            for (int i = 0; i < kPoints; i++)
            {
                const double fHue = (double)i / kPoints + ring * 0.13 + t * 0.03;
                const ZColorVertex center(cx, cy, 0xff000000), tip(Corner(i, r, Hue(fHue, 0.6, 1.0)));
                tColorVertexArray left{ center, Corner(i - 0.5, r * 0.62, Hue(fHue, 0.9, 0.25)), tip };
                tColorVertexArray right{ center, tip, Corner(i + 0.5, r * 0.62, Hue(fHue + 0.05, 0.9, 0.6)) };
                gRasterizer.Rasterize(pDest, left);
                gRasterizer.Rasterize(pDest, right);
            }
        }
    }
};


// Any ZBuffer can be a texture. These have text drawn into them.
class CubeTile : public Tile
{
public:
    CubeTile(const ZRect& rCells) : Tile("Textures", rCells, true) {}

    void Draw(ZBuffer* pDest, double t) override
    {
        if (!mFaces[0].GetPixels())
            MakeFaces();

        uint32_t background[4] = { 0xff182838, 0xff182838, 0xff080c10, 0xff080c10 };
        pDest->FillGradient(background);

        const double cx = mAreaLocal.Width() / 2.0, cy = mAreaLocal.Height() / 2.0;
        const double fScale = min(cx, cy) * 2.3;

        auto Project = [&](double x, double y, double z)
        {
            const double a = t * 0.6, b = 0.5 + 0.35 * sin(t * 0.37);
            const double x1 = x * cos(a) + z * sin(a), z1 = z * cos(a) - x * sin(a);
            const double y2 = y * cos(b) - z1 * sin(b), z2 = z1 * cos(b) + y * sin(b);
            const double fDepth = fScale / (z2 + 4.2);
            return ZFPoint(cx + x1 * fDepth, cy + y2 * fDepth);
        };

        // u and v run along the face, -1 to 1
        auto OnFace = [&](int nFace, double u, double v)
        {
            switch (nFace)
            {
            case 0:  return Project(u, v, -1);
            case 1:  return Project(1, v, u);
            case 2:  return Project(-u, v, 1);
            case 3:  return Project(-1, v, -u);
            case 4:  return Project(u, 1, v);
            default: return Project(u, -1, -v);
            }
        };

        // Textures are mapped flat, so each face is cut up small enough for the perspective not to show.
        const int kCuts = 8;
        for (int nFace = 0; nFace < 6; nFace++)
        {
            const ZFPoint p0(OnFace(nFace, -1, -1)), p1(OnFace(nFace, 1, -1)), p2(OnFace(nFace, 1, 1));
            if ((p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x) <= 0)
                continue;       // facing away

            for (int i = 0; i < kCuts * kCuts; i++)
            {
                const double d = 1.0 / kCuts, u0 = i % kCuts * d, v0 = i / kCuts * d;
                const double u1 = min(1.0, u0 + d * 1.1), v1 = min(1.0, v0 + d * 1.1);      // overlapping a little, so no gaps show between them
                tUVVertexArray quad;
                for (const auto& [u, v] : { pair(u0, v0), pair(u1, v0), pair(u1, v1), pair(u0, v1) })
                {
                    const ZFPoint p(OnFace(nFace, u * 2 - 1, v * 2 - 1));
                    quad.push_back(ZUVVertex(p.x, p.y, u, v));
                }
                gRasterizer.Rasterize(pDest, &mFaces[nFace], quad);
            }
        }
    }

private:
    void MakeFaces()
    {
        const int64_t nSize = 512;
        const char* pText[6] = { "Z", "App", "Frame", "2D", "C++", "ARGB" };
        for (int i = 0; i < 6; i++)
        {
            ZBuffer& face = mFaces[i];
            face.Init(nSize, nSize);
            uint32_t colors[4] = { Hue(i / 6.0, 0.6, 1.0), Hue(i / 6.0 + 0.08, 0.7, 0.8), Hue(i / 6.0 + 0.16, 0.8, 0.5), Hue(i / 6.0 + 0.08, 0.7, 0.8) };
            face.FillGradient(colors);
            ZRect rInside(24, 24, nSize - 24, nSize - 24);
            face.FillAlpha(0x60000000, &rInside);

            ZGUI::Style style(gStyleImageCaption);
            style.fp.nScalePoints = 170 * 1000 / gM;
            style.pos = ZGUI::C;
            style.Font()->DrawTextParagraph(&face, pText[i], face.GetArea(), &style);
        }
    }

    ZBuffer mFaces[6];
};


class SpheresTile : public Tile
{
public:
    SpheresTile(const ZRect& rCells) : Tile("Lit spheres", rCells, true) {}

    void Draw(ZBuffer* pDest, double t) override
    {
        uint32_t background[4] = { 0xff0a0a18, 0xff14102a, 0xff0a0a18, 0xff05050c };
        pDest->FillGradient(background);

        const double cx = mAreaLocal.Width() / 2.0, cy = mAreaLocal.Height() / 2.0;
        const double fSize = min(cx, cy);

        struct Sphere { double x, y, z, r; Z3D::Vec3f color; };
        vector<Sphere> spheres;
        spheres.push_back({ 0, 0, 0, 0.30, Z3D::Vec3f(1.0f, 0.75f, 0.3f) });
        for (int i = 0; i < 14; i++)
        {
            const double a = t * (1.1 - i * 0.045) + i * 2.4;
            const double fOrbit = 0.55 + i * 0.07;
            spheres.push_back({ cos(a) * fOrbit * 1.25, sin(a) * fOrbit * 0.42 + cos(a) * 0.12, sin(a) * fOrbit, 0.06 + (i * 5 % 7) * 0.012, HueVec(i / 14.0, 0.7) });
        }
        sort(spheres.begin(), spheres.end(), [](const Sphere& a, const Sphere& b) { return a.z < b.z; });

        const Z3D::Vec3f light(-1, -1, 2), eye(0, 0, 1), ambient(0.12f, 0.12f, 0.16f), shine(0.8f, 0.8f, 0.8f);
        for (const Sphere& s : spheres)
        {
            const double fNear = 1.0 + s.z * 0.35;
            pDest->DrawSphere(ZPoint((int64_t)(cx + s.x * fSize), (int64_t)(cy + s.y * fSize)), max<int64_t>(2, (int64_t)(s.r * fNear * fSize)),
                light, eye, ambient, s.color, shine, 40.0f);
        }
    }
};


class ShapesTile : public Tile
{
public:
    ShapesTile(const ZRect& rCells) : Tile("Shapes, blending and blur", rCells, false) {}

    void Draw(ZBuffer* pDest, double) override
    {
        const int64_t w = mAreaLocal.Width(), h = mAreaLocal.Height();
        uint32_t background[4] = { 0xff24404a, 0xff3a2a50, 0xff201428, 0xff10242a };
        pDest->FillGradient(background);

        for (int i = 0; i < 5; i++)
            pDest->DrawCircle(ZPoint(w * (i * 2 + 1) / 10, h * (i % 2 ? 30 : 62) / 100), h / 7, Hue(i / 5.0, 0.7, 0.9));
        pDest->Blur((float)(h / 30));

        for (int i = 0; i < 24; i++)
            pDest->DrawAlphaLine(ZColorVertex(w * 0.04, h * 0.08, 0xc0ffffff), ZColorVertex(w * 0.96, h * (0.05 + i * 0.033), Hue(i / 24.0, 0.6, 1.0, 0x20)), 1.5);

        // Rounded rectangles that fade out toward the bottom
        const int64_t nCard = h * 36 / 100;
        for (int i = 0; i < 3; i++)
        {
            ZRect r(0, 0, nCard * 5 / 4, nCard);
            r.Offset(w * (10 + i * 24) / 100, h * (18 + i * 14) / 100);
            const uint32_t nColor = Hue(0.55 + i * 0.14, 0.6, 1.0, 0);
            const int64_t nTop = r.top;
            pDest->FillRounded(r, nCard / 7, [=](int64_t, int64_t y)
            {
                const int64_t nAlpha = 0xd0 - clamp<int64_t>(y - nTop, 0, nCard) * 0x90 / nCard;
                return nColor | ((uint32_t)nAlpha << 24);
            });
        }
    }
};


// Pixels are a plain array, so anything that can fill one can be drawn.
class FractalTile : public Tile
{
public:
    FractalTile(const ZRect& rCells) : Tile("Pixels", rCells, true)
    {
        for (int i = 0; i < 256; i++)
            mColors[i] = Hue(0.6 + i / 256.0 * 0.9, 0.75, min(1.0, i / 60.0));
    }

    void Draw(ZBuffer* pDest, double t) override
    {
        // Worked out at half the size and scaled up
        const int64_t w = max<int64_t>(1, mAreaLocal.Width() / 2), h = max<int64_t>(1, mAreaLocal.Height() / 2);
        if (mSmall.GetArea().Width() != w || mSmall.GetArea().Height() != h)
            mSmall.Init(w, h);

        const float cr = (float)(0.7885 * cos(t * 0.11 + 2.0)), ci = (float)(0.7885 * sin(t * 0.11 + 2.0));
        const float fScale = 2.6f / h;
        uint32_t* pPixel = mSmall.GetPixels();
        for (int64_t y = 0; y < h; y++)
        {
            for (int64_t x = 0; x < w; x++)
            {
                float zr = (x - w / 2) * fScale, zi = (y - h / 2) * fScale;
                int n = 0;
                for (; n < 60 && zr * zr + zi * zi < 16; n++)
                {
                    const float r = zr * zr - zi * zi + cr;
                    zi = 2 * zr * zi + ci;
                    zr = r;
                }
                const float fSmooth = n < 60 ? n + 1 - log2(log2(zr * zr + zi * zi) * 0.5f) : 0;
                *pPixel++ = mColors[clamp((int)(fSmooth * 4.2f), 0, 255)];
            }
        }
        pDest->BltScaled(&mSmall);
    }

private:
    uint32_t    mColors[256];
    ZBuffer     mSmall;
};


// The text the Fonts window draws, set by the controls on their thread and read by the window on its own.
struct TextSettings
{
    string  sText = "ZAppFrame";
    string  sFacename;
    int64_t nLook = 1;          // kTextLooks
    int64_t nSize = 20;         // twentieths of the largest that fits
    bool    bBold = false;
    bool    bItalic = false;
};

static mutex        gTextMutex;
static TextSettings gText;

const char* kTextLooks[] = { "Plain", "Gradient", "Shadowed", "Embossed" };


// One line as large as fits, then the same typeface at one size after another down to 8 pixels.
class FontsTile : public Tile
{
public:
    FontsTile(const ZRect& rCells) : Tile("", rCells, false) { msWinName = "fonts"; }

    void Draw(ZBuffer* pDest, double) override
    {
        TextSettings text;
        {
            const lock_guard<mutex> lock(gTextMutex);
            text = gText;
        }

        const uint32_t nBack = gAppPalette.Get(ZGUI::kRoleSurfaceSunken), nInk = gAppPalette.Get(ZGUI::kRoleText);
        const uint32_t nSubtle = gAppPalette.Get(ZGUI::kRoleTextSubtle), nAccent = gAppPalette.Get(ZGUI::kRoleAccent);
        pDest->Fill(nBack);

        const int64_t w = mAreaLocal.Width(), h = mAreaLocal.Height(), nEdge = gSpacer * 3;
        const ZRect rLarge(nEdge, nEdge, w - nEdge, h * 2 / 5);

        ZGUI::Style style(gStyleGeneralText);
        style.fp.sFacename = text.sFacename;
        style.fp.nWeight = text.bBold ? 700 : 400;
        style.fp.bItalic = text.bItalic;
        style.wrap = false;

        // The large line
        ZGUI::Style large(style);
        large.pos = ZGUI::C;
        if (text.nLook == 0)
            large.look = ZGUI::ZTextLook(ZGUI::ZTextLook::kNormal, nInk, nInk);
        else if (text.nLook == 1)
            large.look = ZGUI::ZTextLook(ZGUI::ZTextLook::kNormal, nInk, nAccent);
        else if (text.nLook == 2)
            large.look = ZGUI::ZTextLook(ZGUI::ZTextLook::kShadowed, nInk, nAccent);
        else
            large.look = ZGUI::ZTextLook(ZGUI::ZTextLook::kEmbossed, nBack, nBack);
        if (!text.sText.empty())
        {
            // Text is as good as in proportion to its size, so measuring it at one gives the size that fits.
            large.fp.nScalePoints = PixelsToScale(100);
            const int64_t nWidth = max<int64_t>(1, large.Font()->StringWidth(text.sText));
            const int64_t nFits = min(rLarge.Height(), 97 * rLarge.Width() / nWidth);
            large.fp.nScalePoints = PixelsToScale(max<int64_t>(8, nFits * text.nSize / 20));
            large.Font()->DrawTextParagraph(pDest, text.sText, rLarge, &large);
        }

        // The sizes, starting with the largest that leaves room for the rest
        const int64_t kSizes[] = { 160, 128, 100, 80, 64, 50, 40, 32, 26, 21, 18, 16, 14, 13, 12, 11, 10, 9, 8 };
        const size_t nSizes = size(kSizes);
        const int64_t nTop = rLarge.bottom + nEdge, nBottom = h - nEdge;
        int64_t nTotal = 0;
        size_t nFirst = nSizes;
        while (nFirst > 0 && nTotal + LineHeight(kSizes[nFirst - 1]) <= nBottom - nTop)
            nTotal += LineHeight(kSizes[--nFirst]);

        ZGUI::Style label(gStyleGeneralText);
        label.fp = ZGUI::TextFont(ZGUI::kTextMicro, gStyleGeneralText.fp.sFacename, 400);
        label.look.SetCol(nSubtle);
        const int64_t nTextLeft = nEdge + label.Font()->StringWidth("000") + nEdge;

        style.look.SetCol(nInk);
        int64_t y = nTop + (nBottom - nTop - nTotal) / 2;
        for (size_t i = nFirst; i < nSizes; i++)
        {
            const int64_t nLine = LineHeight(kSizes[i]);
            style.fp.nScalePoints = PixelsToScale(kSizes[i]);
            tZFontPtr pFont = style.Font();
            const string sLine(WordsThatFit(pFont, w - nEdge - nTextLeft));
            pFont->DrawText(pDest, sLine, pFont->Arrange(ZRect(nTextLeft, y, w - nEdge, y + nLine), sLine, ZGUI::LC), &style.look);

            // Skipped where the lines are closer together than the numbers are tall
            if (nLine >= label.fp.Height() || (nSizes - i) % 3 == 1)
                label.Font()->DrawText(pDest, to_string(kSizes[i]), label.Font()->Arrange(ZRect(nEdge, y, nTextLeft - nEdge, y + nLine), to_string(kSizes[i]), ZGUI::RC), &label.look);
            y += nLine;
        }
    }

private:
    static int64_t LineHeight(int64_t nPixels) { return nPixels + max<int64_t>(3, nPixels / 6); }

    // Font sizes are in thousandths of gM, which follows the size of the display.
    static int64_t PixelsToScale(int64_t nPixels) { return (nPixels * 1000 + gM - 1) / gM; }

    static string WordsThatFit(tZFontPtr pFont, int64_t nWidth)
    {
        const string sAll("The quick brown fox jumps over the lazy dog. 0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz !?&@#$%()[]{}");
        size_t nEnd = sAll.length();
        while (nEnd != string::npos && nEnd > 0 && pFont->StringWidth(sAll.substr(0, nEnd)) > nWidth)
            nEnd = sAll.rfind(' ', nEnd - 1);
        return nEnd == string::npos ? "" : sAll.substr(0, nEnd);
    }
};


const char* kDocStart = R"(# Rich text
This window is a ZWinRichDoc. It takes text in a small subset of markdown and lays it out to the width it has. Resize the app and it wraps again.

It has **bold**, *italic*, keys like `Ctrl+C`, pictures, tables and links.

![Landscape](res/landscape.svg =x110)

## Pages
- [Windows and threads](#windows)
- [Drawing](#drawing)
- [What a page can have in it](#markdown)

> Click a window to fill the app with it, and again to put it back.

## In this app
| Window | What it shows |
|---|---|
| Fonts | One typeface from large to 8 pixels |
| Controls | List box, drop-downs, sliders, switches, text entry, buttons |
| Menus | Drop-down and right-click menus, and a panel whose rows open sidecars |
| Lines | Sums kept as floats, turned into pixels each frame |
| Spheres | Lit spheres |
| Cube | Polygons with a texture |
| Pixels | A Julia set, worked out per pixel |
)";

const char* kDocWindows = R"([< Rich text](#start)

# Windows and threads
Every control and every square here is a ZWin. Each has its own thread, its own message queue and its own buffer of pixels.

1. A message arrives and wakes the window's thread.
2. If that changes how it looks, it marks itself invalid.
3. It paints into its own buffer.
4. The main thread copies what changed, and is visible, to the screen.

A window with nothing to do sleeps, and uses no CPU time.

## Messages
Messages are text, so any window can send one to any other by name. The button marked Quit is given this one:

`{quit_app_confirmed}`

Next: [Drawing](#drawing)
)";

const char* kDocDrawing = R"([< Rich text](#start)

# Drawing
A ZBuffer is a plain array of 32 bit pixels. All drawing is done by the CPU into one of those.

- Text in any installed font
- SVG, JPEG and PNG
- Lines, circles, rounded rectangles and gradients
- Polygons, flat, shaded or textured
- Blur, alpha blending and scaling

## Fonts
| Platform | Drawn with |
|---|---|
| Windows | GDI |
| Linux | stb_truetype |
| macOS | stb_truetype |

Next: [What a page can have in it](#markdown)
)";

const char* kDocMarkdown = R"([< Rich text](#start)

# What a page can have in it
# Heading 1
## Heading 2
### Heading 3
A paragraph with **bold**, *italic*, a key `Esc` and a [link](#start).

- A list
- of items

1. A numbered
2. list

> A callout

---

| Left | Right |
|---|---|
| A table | with a header |

A link goes to another page, or sends a message to the app. [This one](show_app_palette) opens the color palette.
)";

class DocWin : public ZWinRichDoc
{
public:
    DocWin()
    {
        msWinName = "richtext";
        mnInset = gSpacer * 3;
        AddPage("start", kDocStart);
        AddPage("windows", kDocWindows);
        AddPage("drawing", kDocDrawing);
        AddPage("markdown", kDocMarkdown);
    }

    void SetArea(const ZRect& rArea) override
    {
        SizeText(rArea.Width());
        ZWinRichDoc::SetArea(rArea);
    }

    // The document keeps the looks it is given, so it is given them again when the theme changes.
    void ComputeLooks() override
    {
        SizeText(mAreaLocal.Width());
        ZWinRichDoc::ComputeLooks();
    }

    bool OnMouseDownL(int64_t x, int64_t y) override
    {
        if (!ZWinRichDoc::OnMouseDownL(x, y))       // not on a link
            gMessageSystem.Post(ZMessage("{expand;target=grid;tile=" + msWinName + "}"));
        return true;
    }

private:
    void SizeText(int64_t nWidth)
    {
        Looks looks(DefaultLooks());
        const string sFace(looks.body.fp.sFacename);
        const int64_t nBody = clamp<int64_t>(nWidth / 26, 14, max<int64_t>(14, gM * 6 / 5)) * 1000 / gM;
        looks.body.fp = ZFontParams(sFace, nBody);
        looks.h3.fp = ZFontParams(sFace, nBody, 700);
        looks.h2.fp = ZFontParams(sFace, nBody * 5 / 4, 700);
        looks.h1.fp = ZFontParams(sFace, nBody * 3 / 2, 700);
        SetLooks(looks);
    }
};


// The controls, and what they change: the Fonts window, the animations and the theme.
class ControlsWin : public ZWin
{
public:
    ControlsWin()
    {
        msWinName = "controls";
        mbAcceptsCursorMessages = true;
        mIdleSleepMS = 1000;
    }

    bool Init() override
    {
        if (!ZWin::Init())
            return false;

        // Typefaces, each shown in itself. The ones that are all symbols couldn't be read.
        tListItems faces;
        for (const string& sName : gpFontSystem->Facenames())
        {
            bool bSymbols = sName[0] == '.';
            for (const char* pWord : { "Symbol", "dings", "Icons", "Emoji", "Marlett", "MDL2", "MT Extra", "Outlook", "Specialty", "Dingbats", "D050000L" })
                bSymbols |= sName.find(pWord) != string::npos;
            if (!bSymbols)
                faces.push_back(ZListItem(sName, sName));
        }
        for (const char* pName : { "Georgia", "Gelasio", "DejaVu Serif", "Times New Roman" })
        {
            for (size_t i = 0; i < faces.size() && mnFace < 0; i++)
            {
                if (faces[i].sText == pName)
                    mnFace = i;
            }
        }
        mnFace = max<int64_t>(mnFace, 0);
        mFaces = faces;

        mpFaces = new ZWinList(&mnFace);
        mpFaces->SetItems(faces);
        mpFaces->msOnChangeMessage = "{text_changed;target=controls}";

        mpText = new ZWinTextEdit(&mText.sText);
        mpText->mnCharacterLimit = 60;
        mpText->msOnChangeMessage = "{text_changed;target=controls}";

        mpLook = new ZWinDropDown(&mText.nLook);
        mpLook->SetItems(tListItems(begin(kTextLooks), end(kTextLooks)));
        mpLook->msOnChangeMessage = "{text_changed;target=controls}";

        tListItems schemes;
        for (const ZGUI::NamedScheme& scheme : ZGUI::GetSchemes())
            schemes.push_back(ZListItem(scheme.name));
        mnScheme = ZGUI::FindSchemeIndex(gAppPalette.mColorMap);
        mpScheme = new ZWinDropDown(&mnScheme);
        mpScheme->SetItems(schemes);
        mpScheme->msOnChangeMessage = "{scheme_changed;target=controls}";

        mpSize = Slider(&mText.nSize, 4, 20, "{text_changed;target=controls}");
        mpSpeed = Slider(&gnSpeed, 0, 300, "");
        mpLines = Slider(&gnLines, 20, 800, "");
        mpBold = Switch(&mText.bBold, "{text_changed;target=controls}");
        mpItalic = Switch(&mText.bItalic, "{text_changed;target=controls}");
        mpAnimate = Switch(&gbAnimate, "");
        mpColors = Button("Colors...", "{show_app_palette}");
        mpFullScreen = Button("Full screen", "{toggle_fullscreen}");
        mpQuit = Button("Quit", "{quit_app_confirmed}");

        Layout();
        for (ZWin* pWin : initializer_list<ZWin*>{ mpFaces, mpText, mpLook, mpSize, mpBold, mpItalic, mpScheme, mpSpeed, mpLines, mpAnimate, mpColors, mpFullScreen, mpQuit })
            ChildAdd(pWin);
        ShareText();
        return true;
    }

    void SetArea(const ZRect& rArea) override
    {
        ZWin::SetArea(rArea);
        if (mpFaces)
            Layout();
    }

    void ComputeLooks() override
    {
        mnScheme = ZGUI::FindSchemeIndex(gAppPalette.mColorMap);
        if (mpFaces)
            Layout();
        ZWin::ComputeLooks();
        gMessageSystem.Post("{invalidate;target=fonts}");
    }

    bool HandleMessage(const ZMessage& message) override
    {
        if (message.GetType() == "text_changed")
        {
            ShareText();
            return true;
        }
        if (message.GetType() == "scheme_changed")
        {
            ZGUI::ApplyScheme(gAppPalette.mColorMap, ZGUI::GetSchemes()[mnScheme]);
            gMessageSystem.Post("{theme_changed}");
            return true;
        }
        return ZWin::HandleMessage(message);
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;
        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());
        mpSurface->Fill(gAppPalette.Get(ZGUI::kRoleSurfaceSunken));
        for (const Label& label : mLabels)
            mLabelStyle.Font()->DrawText(mpSurface.get(), label.sText, mLabelStyle.Font()->Arrange(label.r, label.sText, ZGUI::LC), &mLabelStyle.look);
        return ZWin::Paint();
    }

private:
    struct Label
    {
        string  sText;
        ZRect   r;
    };

    static ZWinSlider* Slider(int64_t* pnValue, int64_t nMin, int64_t nMax, const string& sMessage)
    {
        ZWinSlider* pSlider = new ZWinSlider(pnValue);
        pSlider->SetSliderRange(nMin, nMax);
        pSlider->mbSlot = true;
        pSlider->mBehavior |= ZWinSlider::kPostOnMove;
        pSlider->SetSliderSetMessage(sMessage);
        return pSlider;
    }

    static ZWinCheck* Switch(bool* pbValue, const string& sMessage)
    {
        ZWinCheck* pCheck = new ZWinCheck(pbValue);
        pCheck->mbSwitch = true;
        pCheck->msButtonMessage = pCheck->msUncheckMessage = sMessage;
        return pCheck;
    }

    static ZWinBtn* Button(const string& sCaption, const string& sMessage)
    {
        ZWinBtn* pBtn = new ZWinBtn();
        pBtn->mCaption.sText = sCaption;
        pBtn->msButtonMessage = sMessage;
        return pBtn;
    }

    void ShareText()
    {
        mText.sFacename = mnFace < (int64_t)mFaces.size() ? mFaces[mnFace].sText : "";
        {
            const lock_guard<mutex> lock(gTextMutex);
            gText = mText;
        }
        gMessageSystem.Post("{invalidate;target=fonts}");
    }

    // The typefaces on the left, and on the right a column of labeled rows. The rows are sized by the
    // text in them, and by the window only when there isn't room for that.
    void Layout()
    {
        const int64_t kRows = 10;
        const int64_t nEdge = gSpacer * 2, w = mAreaLocal.Width(), h = mAreaLocal.Height();
        const int64_t nRow = min((h - nEdge * 2) / kRows, ZGUI::TextHeight(ZGUI::kTextBody) * 9 / 4);
        const int64_t nControl = nRow * 4 / 5;

        mLabelStyle = gStyleGeneralText;
        mLabelStyle.fp = ZGUI::TextFont(ZGUI::kTextBody, gStyleGeneralText.fp.sFacename);
        mLabelStyle.fp.nScalePoints = min(mLabelStyle.fp.nScalePoints, nControl * 2 / 3 * 1000 / gM);
        mLabelStyle.look.SetCol(gAppPalette.Get(ZGUI::kRoleText));
        mLabelStyle.wrap = false;
        mpFaces->SetStyle(mLabelStyle);
        mpLook->SetStyle(mLabelStyle);
        mpScheme->SetStyle(mLabelStyle);

        ZGUI::Style edit(mLabelStyle);
        edit.pos = ZGUI::LC;
        edit.pad = ZGUI::Padding((int32_t)nControl / 4, 0);
        edit.bgCol = gAppPalette.Get(ZGUI::kRoleSurfaceWell);
        mpText->SetStyle(edit);

        ZGUI::Style caption(mLabelStyle);
        caption.pos = ZGUI::C;
        for (ZWinBtn* pBtn : { mpColors, mpFullScreen, mpQuit })
            pBtn->SetCaptionStyle(caption);

        const int64_t nMiddle = w * 2 / 5;
        mpFaces->SetArea(ZRect(nEdge, nEdge, nMiddle - nEdge, h - nEdge));

        const int64_t nLeft = nMiddle + nEdge, nRight = w - nEdge;
        const int64_t nLabelW = mLabelStyle.Font()->StringWidth("Animate") + nEdge * 2;
        mLabels.clear();
        int64_t y = nEdge;
        auto Row = [&](const char* pLabel, ZWin* pWin, int64_t nGap = 0)
        {
            y += nGap;
            mLabels.push_back({ pLabel, ZRect(nLeft, y, nLeft + nLabelW, y + nControl) });
            pWin->SetArea(ZRect(nLeft + nLabelW, y, nRight, y + nControl));
            y += nRow;
        };
        Row("Text", mpText);
        Row("Look", mpLook);
        Row("Size", mpSize);

        // Two switches share a row
        const int64_t nHalf = (nRight - nLeft - nEdge * 2) / 2;
        const int64_t nSwitchW = nControl * 4 / 3;
        mLabels.push_back({ "Bold", ZRect(nLeft, y, nLeft + nLabelW, y + nControl) });
        mpBold->SetArea(ZRect(nLeft + nLabelW, y, nLeft + nLabelW + nSwitchW, y + nControl));
        const int64_t nItalic = max(nLeft + nHalf + nEdge * 2, nLeft + nLabelW + nSwitchW + nEdge * 2);
        mLabels.push_back({ "Italic", ZRect(nItalic, y, nItalic + nLabelW, y + nControl) });
        mpItalic->SetArea(ZRect(nItalic + nLabelW, y, nItalic + nLabelW + nSwitchW, y + nControl));
        y += nRow;

        // What is left over goes between the groups
        const int64_t nGap = max<int64_t>(0, (h - nEdge * 2 - nRow * kRows) / 2);
        Row("Theme", mpScheme, nGap);
        Row("Speed", mpSpeed);
        Row("Lines", mpLines);
        mLabels.push_back({ "Animate", ZRect(nLeft, y, nLeft + nLabelW, y + nControl) });
        mpAnimate->SetArea(ZRect(nLeft + nLabelW, y, nLeft + nLabelW + nSwitchW, y + nControl));

        const int64_t nButtonW = (nRight - nLeft - nEdge * 2) / 3;
        int64_t x = nLeft;
        for (ZWinBtn* pBtn : { mpColors, mpFullScreen, mpQuit })
        {
            pBtn->SetArea(ZRect(x, h - nEdge - nControl, x + nButtonW, h - nEdge));
            x += nButtonW + nEdge;
        }
        Invalidate();
    }

    TextSettings    mText;
    tListItems      mFaces;
    int64_t         mnFace = -1;
    int64_t         mnScheme = -1;

    vector<Label>   mLabels;
    ZGUI::Style     mLabelStyle;
    ZWinList*       mpFaces = nullptr;
    ZWinTextEdit*   mpText = nullptr;
    ZWinDropDown*   mpLook = nullptr;
    ZWinDropDown*   mpScheme = nullptr;
    ZWinSlider*     mpSize = nullptr;
    ZWinSlider*     mpSpeed = nullptr;
    ZWinSlider*     mpLines = nullptr;
    ZWinCheck*      mpBold = nullptr;
    ZWinCheck*      mpItalic = nullptr;
    ZWinCheck*      mpAnimate = nullptr;
    ZWinBtn*        mpColors = nullptr;
    ZWinBtn*        mpFullScreen = nullptr;
    ZWinBtn*        mpQuit = nullptr;
};


// ZWinMenu: a menu bar, a right-click menu, and a panel whose rows open their choices as a sidecar.
class MenusWin : public ZWin
{
public:
    MenusWin()
    {
        msWinName = "menus";
        mbAcceptsCursorMessages = true;
        mIdleSleepMS = 50;
    }

    // Its title or row stays lit until the menu is gone.
    bool Process() override
    {
        if ((mnTitle < 0 && mnRow < 0) || ZWinMenu::Up())
            return false;
        mnTitle = mnRow = -1;
        Invalidate();
        return true;
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;
        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());
        const D::Colors c(D::Palette());
        const D::Metrics m(D::Measure());
        mpSurface->Fill(c.frame);

        for (int64_t i = 0; i < kTitles; i++)
        {
            const ZRect r(TitleRect(i));
            if (i == mnTitle)
                D::Hovered(mpSurface.get(), r);
            D::DrawLabel(mpSurface.get(), kTitleNames[i], r, ZGUI::kTextBody, c.text, ZGUI::C);
        }

        const ZRect rPanel(PanelRect());
        D::Card(mpSurface.get(), rPanel, c.panel);
        if (!D::Studio())
            D::Outline(mpSurface.get(), rPanel, c.border);
        D::DrawLabel(mpSurface.get(), "Export image", ZRect(rPanel.left + m.nPad * 2, rPanel.top + m.nPad, rPanel.right, rPanel.top + m.nPad + m.nHeader), ZGUI::kTextBody, c.title, ZGUI::LC, 700);
        for (int64_t i = 0; i < kRows; i++)
        {
            const ZRect r(RowRect(i));
            const bool bOpen = i == mnRow;
            D::DrawLabel(mpSurface.get(), kRowSpecs[i].pName, r, ZGUI::kTextBody, bOpen ? c.accent : c.text, ZGUI::LC);
            D::DrawIcon(mpSurface.get(), OpensDown() ? "chev_d" : "chev_r", ZRect(r.right - m.nIcon, r.top, r.right, r.bottom), bOpen ? c.accent : c.dim, m.nIcon * 85 / 100);
            D::DrawLabel(mpSurface.get(), kRowSpecs[i].choices[mChoice[i]], ZRect(r.left, r.top, r.right - m.nIcon - m.nPad / 2, r.bottom), ZGUI::kTextCaption, bOpen ? c.accent : c.dim, ZGUI::RC);
            D::Hairline(mpSurface.get(), r.left, r.bottom - 1, r.right - 1, r.bottom - 1, c.border);
        }

        D::DrawLabel(mpSurface.get(), "Right-click for a menu", ZRect(rPanel.right + m.nPad * 2, mAreaLocal.bottom - m.nRow, mAreaLocal.right - m.nPad * 2, mAreaLocal.bottom), ZGUI::kTextCaption, c.faint, ZGUI::RC);
        return ZWin::Paint();
    }

    bool OnMouseDownL(int64_t x, int64_t y) override
    {
        for (int64_t i = 0; i < kTitles; i++)
        {
            if (TitleRect(i).PtInRect(x, y))
                OpenTitle(i);
        }
        for (int64_t i = 0; i < kRows; i++)
        {
            if (RowRect(i).PtInRect(x, y))
                OpenRow(i);
        }
        return true;
    }

    bool OnMouseDownR(int64_t x, int64_t y) override
    {
        ZWinMenu::Show(ViewItems(), LocalToAbs(ZRect(x, y, x + 1, y + 1)));
        return true;
    }

    bool HandleMessage(const ZMessage& message) override
    {
        const string sType(message.GetType());
        const int64_t n = message.HasParam("n") ? stoll(message.GetParam("n")) : 0;
        if (sType == "open_title")
            OpenTitle(n);
        else if (sType == "open_row")
            OpenRow(n);
        else if (sType == "choose")
            mChoice[stoll(message.GetParam("row"))] = n;
        else if (sType == "skin")
        {
            D::gSkinChoice = (D::eSkin)n;
            gMessageSystem.Post("{theme_changed}");
        }
        else if (sType == "scheme")
        {
            ZGUI::ApplyScheme(gAppPalette.mColorMap, ZGUI::GetSchemes()[n]);
            gMessageSystem.Post("{theme_changed}");
        }
        else if (sType == "animate")
        {
            gbAnimate = !gbAnimate;
            gMessageSystem.Post("{invalidate;target=controls}");
        }
        else
            return ZWin::HandleMessage(message);
        Invalidate();
        return true;
    }

private:
    typedef ZWinMenu::Item tItem;

    struct RowSpec
    {
        const char*     pName;
        vector<string>  choices;
    };
    inline static const RowSpec kRowSpecs[] =
    {
        { "Format",         { "JPEG", "PNG", "WebP" } },
        { "Long edge",      { "Original", "3840 px", "2400 px", "1600 px" } },
        { "Color profile",  { "sRGB", "Display P3", "Adobe RGB" } },
        { "Choices open",   { "Right", "Below" } },
    };
    static const int64_t kRows = 4;
    inline static const char* kTitleNames[] = { "App", "View" };
    static const int64_t kTitles = 2;

    bool OpensDown() const { return mChoice[3] == 1; }

    ZRect TitleRect(int64_t i) const
    {
        const D::Metrics m(D::Measure());
        int64_t x = m.nPad;
        for (int64_t j = 0; j < i; j++)
            x += D::TextW(kTitleNames[j], ZGUI::kTextBody) + m.nPad * 3;
        return ZRect(x, m.nPad / 2, x + D::TextW(kTitleNames[i], ZGUI::kTextBody) + m.nPad * 3, m.nPad / 2 + m.nMenuBar);
    }

    ZRect PanelRect() const
    {
        const D::Metrics m(D::Measure());
        const int64_t y = m.nPad + m.nMenuBar;
        return ZRect(m.nPad * 2, y, m.nPad * 2 + m.nText * 18, y + m.nPad * 2 + m.nHeader + m.nRow * (kRows + 2));      // as tall as the longest of the sidecars
    }

    ZRect RowRect(int64_t i) const
    {
        const D::Metrics m(D::Measure());
        const ZRect r(PanelRect());
        const int64_t y = r.top + m.nPad + m.nHeader + m.nRow * i;
        return ZRect(r.left + m.nPad * 2, y, r.right - m.nPad * 2, y + m.nRow);
    }

    static tItem Pick(const string& sText, const string& sMessage, bool bChecked = false)
    {
        tItem item;
        item.sText = sText;
        item.sMessage = sMessage;
        item.bChecked = bChecked;
        return item;
    }

    static vector<tItem> ViewItems()
    {
        tItem skin(Pick("Skin", ""));
        const pair<const char*, D::eSkin> skins[] = { { "Studio", D::kSkinStudio }, { "Dock", D::kSkinDock } };
        for (const auto& [pName, eSkin] : skins)
            skin.sub.push_back(Pick(pName, "{skin;target=menus;n=" + to_string(eSkin) + "}", D::Skin() == eSkin));

        tItem theme(Pick("Theme", ""));
        const auto& schemes = ZGUI::GetSchemes();
        const int64_t nScheme = ZGUI::FindSchemeIndex(gAppPalette.mColorMap);
        for (int64_t i = 0; i < (int64_t)schemes.size(); i++)
            theme.sub.push_back(Pick(schemes[i].name, "{scheme;target=menus;n=" + to_string(i) + "}", i == nScheme));

        return { skin, theme, tItem(), Pick("Wedges and dials", "{expand;target=grid;tile=gauges}"), Pick("Animate", "{animate;target=menus}", gbAnimate) };
    }

    void OpenTitle(int64_t n)
    {
        vector<tItem> items(ViewItems());
        if (n == 0)
        {
            items = { Pick("Colors...", "{show_app_palette}"), Pick("Full screen", "{toggle_fullscreen}"), tItem(), Pick("Quit", "{quit_app_confirmed}") };
            items[0].sIcon = "adjust";
            items[1].sIcon = "fullscreen";
        }

        ZWinMenu::tBar bar;
        for (int64_t i = 0; i < kTitles; i++)
            bar.push_back({ LocalToAbs(TitleRect(i)), "{open_title;target=menus;n=" + to_string(i) + "}" });
        mnTitle = n;
        ZWinMenu::Show(items, bar[n].rAbs, bar, n);
        Invalidate();
    }

    void OpenRow(int64_t n)
    {
        vector<tItem> items;
        items.push_back(Pick(kRowSpecs[n].pName, ""));
        items[0].bHeading = true;
        for (int64_t i = 0; i < (int64_t)kRowSpecs[n].choices.size(); i++)
            items.push_back(Pick(kRowSpecs[n].choices[i], "{choose;target=menus;row=" + to_string(n) + ";n=" + to_string(i) + "}", i == mChoice[n]));

        ZWinMenu::tBar rows;
        for (int64_t i = 0; i < kRows; i++)
            rows.push_back({ LocalToAbs(RowRect(i)), "{open_row;target=menus;n=" + to_string(i) + "}" });
        mnRow = n;
        ZWinMenu::ShowSidecar(items, LocalToAbs(PanelRect()), rows, n, OpensDown() ? ZWinMenu::kBottom : ZWinMenu::kRight);
        Invalidate();
    }

    int64_t     mChoice[kRows] = { 0, 2, 0, 0 };
    int64_t     mnTitle = -1;       // whose menu is open
    int64_t     mnRow = -1;         // and whose sidecar
};


// The same numbers three ways: today's slider, a wedge and a dial. The ones in a row share a number, so
// moving one moves the others.
class GaugesWin : public ZWin
{
public:
    GaugesWin()
    {
        msWinName = "gauges";
        mbAcceptsCursorMessages = true;
        mIdleSleepMS = 1000;
    }

    bool Init() override
    {
        if (!ZWin::Init())
            return false;

        for (int64_t i = 0; i < kRows; i++)
        {
            const RowSpec& spec = kSpecs[i];
            Row& row = mRows[i];
            row.nValue = spec.nValue;

            row.pSlider = new ZWinSlider(&row.nValue);
            row.pSlider->SetSliderRange(spec.nMin, spec.nMax);
            row.pSlider->mbSlot = true;
            row.pSlider->mBehavior |= ZWinSlider::kPostOnMove;
            row.pSlider->SetSliderSetMessage("{gauge_moved;target=gauges}");

            row.pWedge = new ZWinWedge(&row.nValue);
            row.pDial = new ZWinDial(&row.nValue);
            row.pWedge->SetRange((double)spec.nMin, (double)spec.nMax, (double)spec.nDefault);
            if (spec.bAngle)
                row.pDial->SetAngle((double)spec.nMin, spec.nMax == 359 ? 360.0 : (double)spec.nMax, (double)spec.nDefault);
            else
                row.pDial->SetRange((double)spec.nMin, (double)spec.nMax, (double)spec.nDefault);
            row.pWedge->SetText(spec.pName, spec.pUnit);
            row.pDial->SetText("", spec.pUnit, 0, ZWinGauge::kTextInside);
            for (ZWinGauge* pGauge : initializer_list<ZWinGauge*>{ row.pWedge, row.pDial })
            {
                pGauge->SetMessage("{gauge_moved;target=gauges}", true);
                pGauge->SetEnabled(i != kRows - 1);
            }
            ChildAdd(row.pSlider);
            ChildAdd(row.pWedge);
            ChildAdd(row.pDial);
        }

        const char* kNames[kStanding] = { "Lows", "Mids", "Highs", "Tint", "Off" };
        for (int64_t i = 0; i < kStanding; i++)
        {
            mStanding[i] = new ZWinWedge(&mnStanding[i]);
            mStanding[i]->SetRange(i == 3 ? -50 : 0, i == 3 ? 50 : 100, 0);
            mStanding[i]->SetText(kNames[i]);
            mStanding[i]->SetEnabled(i != 4);
            ChildAdd(mStanding[i]);
        }
        const double kSizes[kSmall] = { 2.2, 3.0, 4.0 };    // rows high
        for (int64_t i = 0; i < kSmall; i++)
        {
            mfSmall[i] = kSizes[i];
            mSmallDials[i] = new ZWinDial(&mnSmall);
            mSmallDials[i]->SetAngle(0, 360);
            mSmallDials[i]->SetText("", "\xC2\xB0", 0, ZWinGauge::kTextInside);
            mSmallDials[i]->SetMessage("{gauge_moved;target=gauges}", true);
            ChildAdd(mSmallDials[i]);
            mSmallWedges[i] = new ZWinWedge(&mnSmallWedge);
            mSmallWedges[i]->SetRange(0, 100, 50);
            mSmallWedges[i]->SetText("", "", 0, ZWinGauge::kTextNone);
            mSmallWedges[i]->SetMessage("{gauge_moved;target=gauges}", true);
            ChildAdd(mSmallWedges[i]);
        }

        tListItems schemes;
        for (const ZGUI::NamedScheme& scheme : ZGUI::GetSchemes())
            schemes.push_back(ZListItem(scheme.name));
        mpScheme = new ZWinDropDown(&mnScheme);
        mpScheme->SetItems(schemes);
        mpScheme->msOnChangeMessage = "{scheme_changed;target=gauges}";
        ChildAdd(mpScheme);
        const pair<const char*, const char*> kButtons[kKeys] = { { "Studio", "{skin;target=gauges;n=1}" }, { "Pro", "{skin;target=gauges;n=2}" }, { "Simple", "{skin;target=gauges;n=0}" }, { "The other controls", "{expand;target=grid;tile=gauges}" } };
        for (int64_t i = 0; i < kKeys; i++)
        {
            mKeys[i] = new ZWinBtn();
            mKeys[i]->mCaption.sText = kButtons[i].first;
            mKeys[i]->msButtonMessage = kButtons[i].second;
            ChildAdd(mKeys[i]);
        }
        mbMade = true;
        Layout();
        return true;
    }

    void SetArea(const ZRect& rArea) override
    {
        ZWin::SetArea(rArea);
        if (mbMade)
            Layout();
    }

    void ComputeLooks() override
    {
        mnScheme = ZGUI::FindSchemeIndex(gAppPalette.mColorMap);
        if (mbMade)
            Layout();
        ZWin::ComputeLooks();
    }

    bool HandleMessage(const ZMessage& message) override
    {
        const string sType(message.GetType());
        if (sType == "gauge_moved")
        {
            for (Row& row : mRows)
                row.pSlider->Invalidate();      // the gauges see a changed number for themselves, in their own time
            for (Row& row : mRows)
            {
                row.pWedge->Invalidate();
                row.pDial->Invalidate();
            }
            for (int64_t i = 0; i < kSmall; i++)
            {
                mSmallDials[i]->Invalidate();
                mSmallWedges[i]->Invalidate();
            }
            return true;
        }
        if (sType == "scheme_changed")
        {
            ZGUI::ApplyScheme(gAppPalette.mColorMap, ZGUI::GetSchemes()[mnScheme]);
            gMessageSystem.Post("{theme_changed}");
            return true;
        }
        if (sType == "skin")
        {
            // Simple has no docked panels and takes its look from the theme's finish alone.
            const int64_t n = SH::ToInt(message.GetParam("n"));
            D::gActive = n != 0;
            D::gSkinChoice = n ? (D::eSkin)n : D::kSkinDock;
            gMessageSystem.Post("{theme_changed}");
            return true;
        }
        return ZWin::HandleMessage(message);
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;
        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());
        const D::Colors c(D::Palette());
        ZBuffer* pDst = mpSurface.get();
        pDst->Fill(c.frame);
        for (const ZRect& r : { mrTable, mrSide, mrSizes })
        {
            D::Card(pDst, r, c.panel);
            if (!D::Studio())
                D::Outline(pDst, r, c.edge);
        }
        for (const Label& label : mLabels)
            D::DrawLabel(pDst, label.sText, label.r, label.role, label.bFaint ? c.dim : c.title, label.pos, label.bFaint ? -1 : 600);
        return ZWin::Paint();
    }

private:
    static const int64_t kRows = 5, kStanding = 5, kSmall = 3, kKeys = 4;

    struct RowSpec
    {
        const char* pName;
        const char* pUnit;
        int64_t     nMin, nMax, nDefault, nValue;
        bool        bAngle;
    };
    inline static const RowSpec kSpecs[kRows] =
    {
        { "Contrast",   "",         0,    100, 0, 62,  false },
        { "Brightness", "",         -100, 100, 0, -38, false },
        { "Straighten", "\xC2\xB0", -45,  45,  0, 12,  true },
        { "Turn",       "\xC2\xB0", 0,    359, 0, 135, true },
        { "Disabled",   "%",        0,    100, 0, 40,  false },
    };

    struct Row
    {
        int64_t     nValue = 0;
        ZWinSlider* pSlider = nullptr;
        ZWinWedge*  pWedge = nullptr;
        ZWinDial*   pDial = nullptr;
    };
    struct Label
    {
        string          sText;
        ZRect           r;
        ZGUI::eTextRole role;
        ZGUI::ePosition pos;
        bool            bFaint;
    };

    void Layout()
    {
        const D::Metrics m(D::Measure());
        const int64_t w = mAreaLocal.Width(), h = mAreaLocal.Height();
        const int64_t nEdge = m.nPad * 2;
        mLabels.clear();

        // The skins and the theme along the top.
        const int64_t nKeyH = m.nRow * 5 / 4;
        ZGUI::Style caption(D::Text(ZGUI::kTextBody, gAppPalette.Get(ZGUI::kRoleText), ZGUI::C));
        int64_t x = nEdge;
        for (ZWinBtn* pKey : mKeys)
        {
            const int64_t nW = D::TextW(pKey->mCaption.sText, ZGUI::kTextBody) + m.nText * 3;
            pKey->SetCaptionStyle(caption);
            pKey->SetArea(ZRect(x, nEdge, x + nW, nEdge + nKeyH));
            x += nW + m.nPad;
        }
        caption.pos = ZGUI::LC;
        mpScheme->SetStyle(caption);
        mpScheme->SetArea(ZRect(x + nEdge, nEdge, min(w - nEdge, x + nEdge + m.nText * 16), nEdge + nKeyH));

        const int64_t nTop = nEdge * 2 + nKeyH, nSplit = w * 62 / 100;
        mrTable.Set(nEdge, nTop, nSplit, h - nEdge);
        mrSide.Set(nSplit + nEdge, nTop, w - nEdge, nTop + (h - nEdge - nTop) * 52 / 100);
        mrSizes.Set(mrSide.left, mrSide.bottom + nEdge, mrSide.right, h - nEdge);

        // The table: a row a number, a column a control.
        const ZRect rIn(mrTable.left + nEdge, mrTable.top + nEdge, mrTable.right - nEdge, mrTable.bottom - nEdge);
        const int64_t nName = m.nText * 7;
        const int64_t nCol = (rIn.Width() - nName) / 3, nRow = (rIn.Height() - m.nHeader) / kRows;
        const char* kHeads[] = { "Today's slider", "Wedge", "Dial" };
        for (int64_t i = 0; i < 3; i++)
            mLabels.push_back({ kHeads[i], ZRect(rIn.left + nName + nCol * i, rIn.top, rIn.left + nName + nCol * (i + 1), rIn.top + m.nHeader), ZGUI::kTextBody, ZGUI::C, false });
        for (int64_t i = 0; i < kRows; i++)
        {
            const int64_t y = rIn.top + m.nHeader + nRow * i, nMiddle = y + nRow / 2, xCol = rIn.left + nName;
            mLabels.push_back({ kSpecs[i].pName, ZRect(rIn.left, y, rIn.left + nName, y + nRow), ZGUI::kTextBody, ZGUI::LC, true });
            const int64_t nSide = nEdge, nWide = min(nCol - nSide * 2, m.nText * 17);
            const int64_t xs = xCol + (nCol - nWide) / 2;
            mRows[i].pSlider->SetArea(ZRect(xs, nMiddle - m.nRow / 2, xs + nWide, nMiddle + m.nRow / 2));
            const int64_t nWedgeH = min(nRow - m.nPad, ZWinGauge::TextRowHeight() + m.nRow * 5 / 4);
            mRows[i].pWedge->SetArea(ZRect(xs + nCol, nMiddle - nWedgeH / 2, xs + nCol + nWide, nMiddle - nWedgeH / 2 + nWedgeH));
            const int64_t nDial = min(nRow - m.nPad, m.nText * 7);
            mRows[i].pDial->SetArea(ZRect(xCol + nCol * 2 + (nCol - nDial) / 2, nMiddle - nDial / 2, xCol + nCol * 2 + (nCol + nDial) / 2, nMiddle - nDial / 2 + nDial));
        }

        // Standing.
        const ZRect rUp(mrSide.left + nEdge, mrSide.top + nEdge, mrSide.right - nEdge, mrSide.bottom - nEdge);
        mLabels.push_back({ "Standing", ZRect(rUp.left, rUp.top, rUp.right, rUp.top + m.nHeader), ZGUI::kTextBody, ZGUI::LC, false });
        const int64_t nUp = rUp.Width() / kStanding;
        for (int64_t i = 0; i < kStanding; i++)
        {
            const int64_t nW = min(nUp - m.nPad, m.nText * 5), xw = rUp.left + nUp * i + (nUp - nW) / 2;
            mStanding[i]->SetArea(ZRect(xw, rUp.top + m.nHeader, xw + nW, rUp.bottom));
        }

        // How small they can go.
        const ZRect rSm(mrSizes.left + nEdge, mrSizes.top + nEdge, mrSizes.right - nEdge, mrSizes.bottom - nEdge);
        mLabels.push_back({ "Smaller and larger", ZRect(rSm.left, rSm.top, rSm.right, rSm.top + m.nHeader), ZGUI::kTextBody, ZGUI::LC, false });
        int64_t xs = rSm.left;
        int64_t yw = rSm.top + m.nHeader + m.nPad;
        for (int64_t i = 0; i < kSmall; i++)
        {
            const int64_t nDial = (int64_t)(mfSmall[i] * m.nText);
            mSmallDials[i]->SetArea(ZRect(xs, yw, xs + nDial, yw + nDial));
            xs += nDial + nEdge;
        }
        const bool bBeside = rSm.right - xs > m.nText * 9;
        if (!bBeside)
        {
            yw += (int64_t)(mfSmall[kSmall - 1] * m.nText) + m.nPad;
            xs = rSm.left;
        }
        for (int64_t i = 0; i < kSmall; i++)
        {
            const int64_t nHigh = m.nText * (4 + i * 2) / 4;
            mSmallWedges[i]->SetArea(ZRect(xs, yw, min(rSm.right, xs + m.nText * (7 + i * 4)), yw + nHigh));
            yw += nHigh + m.nPad;
        }
        Invalidate();
    }

    Row         mRows[kRows];
    int64_t     mnStanding[kStanding] = { 35, 60, 85, 18, 50 };
    ZWinWedge*  mStanding[kStanding] = {};
    int64_t     mnSmall = 300, mnSmallWedge = 70;
    double      mfSmall[kSmall] = {};
    ZWinDial*   mSmallDials[kSmall] = {};
    ZWinWedge*  mSmallWedges[kSmall] = {};
    ZWinBtn*    mKeys[kKeys] = {};
    int64_t     mnScheme = -1;
    ZWinDropDown* mpScheme = nullptr;
    ZRect       mrTable, mrSide, mrSizes;
    vector<Label> mLabels;
    bool        mbMade = false;
};


// Lays the windows out, and again whenever the app's window changes size.
class GridWin : public ZWin
{
public:
    GridWin()
    {
        msWinName = "grid";
        mbAcceptsCursorMessages = true;     // without this none of its children get them either
        mIdleSleepMS = 1000;
    }

    bool Init() override
    {
        if (!ZWin::Init())
            return false;

        Add(new DocWin(), ZRect(0, 0, 1, 2));
        Add(new FontsTile(ZRect(1, 0, 3, 1)));
        Add(new MenusWin(), ZRect(1, 1, 3, 2));
        Add(new ControlsWin(), ZRect(3, 0, 5, 1));
        Add(new LinesTile(ZRect(3, 1, 4, 2)));
        Add(new SpheresTile(ZRect(4, 1, 5, 2)));
        Add(new SVGTile(ZRect(0, 2, 1, 3)));
        Add(new CubeTile(ZRect(1, 2, 2, 3)));
        Add(new PolygonsTile(ZRect(2, 2, 3, 3)));
        Add(new FractalTile(ZRect(3, 2, 4, 3)));
        Add(new ShapesTile(ZRect(4, 2, 5, 3)));
        Add(new GaugesWin(), ZRect());      // a page of its own, and the first to be seen
        msExpanded = "gauges";
        Layout();
        return true;
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;
        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());
        mpSurface->Fill(gAppPalette.Get(ZGUI::kRoleBase));
        return ZWin::Paint();
    }

    bool HandleMessage(const ZMessage& message) override
    {
        if (message.GetType() == "expand")
        {
            msExpanded = msExpanded.empty() ? message.GetParam("tile") : "";
            Layout();
            return true;
        }
        return ZWin::HandleMessage(message);
    }

    bool OnParentAreaChange() override
    {
        SetArea(mpParentWin->GetArea());
        Layout();
        return ZWin::OnParentAreaChange();
    }

private:
    struct Cell
    {
        ZWin*   pWin;
        ZRect   rCells;
    };

    void Add(ZWin* pWin, const ZRect& rCells)
    {
        pWin->SetArea(CellArea(rCells));
        ChildAdd(pWin);
        mCells.push_back({ pWin, rCells });
    }

    void Add(Tile* pTile) { Add(pTile, pTile->mrCells); }

    // The grid is 5 by 3.
    ZRect CellArea(const ZRect& rCells)
    {
        const int64_t w = mAreaLocal.Width() - gSpacer, h = mAreaLocal.Height() - gSpacer;
        return ZRect(rCells.left * w / 5 + gSpacer, rCells.top * h / 3 + gSpacer, rCells.right * w / 5, rCells.bottom * h / 3);
    }

    void Layout()
    {
        for (const Cell& cell : mCells)
        {
            const bool bExpanded = cell.pWin->msWinName == msExpanded;
            const bool bPage = cell.rCells.right <= cell.rCells.left;       // only ever seen filling the app
            cell.pWin->SetArea(bExpanded || bPage ? mAreaLocal : CellArea(cell.rCells));
            cell.pWin->SetVisible(bExpanded || (msExpanded.empty() && !bPage));
            cell.pWin->Invalidate();
        }
        Invalidate();
    }

    vector<Cell>    mCells;
    string          msExpanded;     // name of the window filling the app, or empty
};

void CreateWindows()
{
    // Fonts are otherwise saved to disk complete, which is quicker the next time but not when trying one after another.
    gpFontSystem->SetCaching(false);
    D::gSkinChoice = D::kSkinStudio;
    D::gActive = true;

    GridWin* pGrid = new GridWin();
    pGrid->SetArea(grFullArea);
    gpMainWin->ChildAdd(pGrid);
}

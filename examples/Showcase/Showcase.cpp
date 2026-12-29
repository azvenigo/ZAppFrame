// A window full of windows, each drawing something different on its own thread.
// Click one to fill the app with it, and again to put it back.

#include "App.h"
#include "ZMainWin.h"
#include "ZWinControlPanel.h"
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
#include <vector>

using namespace std;

const char* gpAppName = "ZAppFrameShowcase";

const double kPi = 3.14159265358979;
const int64_t kFrameMS = 16;

// What the control panel changes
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
        style.fp.nScalePoints = 650;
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


class TextTile : public Tile
{
public:
    TextTile(const ZRect& rCells) : Tile("Text", rCells, false) {}

    void Draw(ZBuffer* pDest, double) override
    {
        uint32_t background[4] = { 0xff30343c, 0xff30343c, 0xff181a1e, 0xff181a1e };
        pDest->FillGradient(background);

        DrawLine(pDest, "Gradient", 0.06, 0.30, 0.24, ZGUI::ZTextLook(ZGUI::ZTextLook::kNormal, 0xffffe070, 0xffff5030));
        DrawLine(pDest, "Shadowed", 0.30, 0.50, 0.18, ZGUI::ZTextLook(ZGUI::ZTextLook::kShadowed, 0xffffffff, 0xff70c0ff));
        DrawLine(pDest, "Embossed", 0.50, 0.68, 0.18, ZGUI::ZTextLook(ZGUI::ZTextLook::kEmbossed, 0xff50545c, 0xff50545c));
        DrawLine(pDest, "and small, wrapped to fit whatever rectangle it is given", 0.68, 0.88, 0.065, ZGUI::ZTextLook(ZGUI::ZTextLook::kNormal, 0xffc0c0c0, 0xffc0c0c0));
    }

private:
    // Sizes are fractions of the window's height.
    void DrawLine(ZBuffer* pDest, const string& sText, double fTop, double fBottom, double fSize, const ZGUI::ZTextLook& look)
    {
        const int64_t h = mAreaLocal.Height();
        ZGUI::Style style(gStyleCaption);
        style.fp.nScalePoints = (int64_t)(fSize * h * 1000 / gM);
        style.look = look;
        style.pos = ZGUI::C;
        style.wrap = true;
        style.Font()->DrawTextParagraph(pDest, sText, ZRect(gM, (int64_t)(fTop * h), mAreaLocal.Width() - gM, (int64_t)(fBottom * h)), &style);
    }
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


// Lays the tiles out, and again whenever the app's window changes size.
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

        AddTile(new LinesTile(ZRect(0, 0, 2, 2)));
        AddTile(new SVGTile(ZRect(2, 0, 3, 1)));
        AddTile(new SpheresTile(ZRect(3, 0, 4, 1)));
        AddTile(new CubeTile(ZRect(2, 1, 3, 2)));
        AddTile(new PolygonsTile(ZRect(3, 1, 4, 2)));
        AddTile(new FractalTile(ZRect(1, 2, 2, 3)));
        AddTile(new TextTile(ZRect(2, 2, 3, 3)));
        AddTile(new ShapesTile(ZRect(3, 2, 4, 3)));

        MakeControls();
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
    void AddTile(Tile* pTile)
    {
        pTile->SetArea(CellArea(pTile->mrCells));
        ChildAdd(pTile);
        mTiles.push_back(pTile);
    }

    // The grid is 4 by 3.
    ZRect CellArea(const ZRect& rCells)
    {
        const int64_t w = mAreaLocal.Width() - gSpacer, h = mAreaLocal.Height() - gSpacer;
        return ZRect(rCells.left * w / 4 + gSpacer, rCells.top * h / 3 + gSpacer, rCells.right * w / 4, rCells.bottom * h / 3);
    }

    void Layout()
    {
        for (Tile* pTile : mTiles)
        {
            const bool bExpanded = pTile->msWinName == msExpanded;
            pTile->SetArea(bExpanded ? mAreaLocal : CellArea(pTile->mrCells));
            pTile->SetVisible(bExpanded || msExpanded.empty());
            pTile->Invalidate();
        }
        if (mpControls)
        {
            const ZRect rCell(CellArea(ZRect(0, 2, 1, 3)));
            mpControls->MoveTo(rCell.left, rCell.top);
            mpControls->SetVisible(msExpanded.empty());
        }
        Invalidate();
    }

    void MakeControls()
    {
        const ZRect rCell(CellArea(ZRect(0, 2, 1, 3)));
        gnControlPanelEdge = gSpacer * 2;
        gnControlPanelButtonHeight = (rCell.Height() - gnControlPanelEdge * 2) / 7;

        mpControls = new ZWinControlPanel();
        mpControls->SetArea(rCell);
        mpControls->Init();
        mpControls->Caption("speed", "Speed");
        mpControls->Slider("speed", &gnSpeed, 0, 300, 1, 0.15, "", true);
        mpControls->Caption("lines", "Lines");
        mpControls->Slider("lines", &gnLines, 20, 800, 1, 0.15, "", true);
        mpControls->Toggle("animate", &gbAnimate, "Animate");
        mpControls->Button("fullscreen", "Full screen", "{toggle_fullscreen}");
        mpControls->Button("quit", "Quit", "{quit_app_confirmed}");
        ChildAdd(mpControls);
    }

    vector<Tile*>       mTiles;
    ZWinControlPanel*   mpControls = nullptr;
    string              msExpanded;     // name of the tile filling the window, or empty
};

void CreateWindows()
{
    GridWin* pGrid = new GridWin();
    pGrid->SetArea(grFullArea);
    gpMainWin->ChildAdd(pGrid);
}

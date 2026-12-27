#include "ZAnimObjects.h"
#include "ZBuffer.h"
#include "ZFont.h"
#include "ZTimer.h"
#include "ZDebug.h"
#include "ZGraphicSystem.h"
#include "ZScreenBuffer.h"
#include "ZMessageSystem.h"
#include "ZTransformable.h"
#include "math.h"
#include "ZStringHelpers.h"
#include "ZGUIStyle.h"
#include "RandHelpers.h"

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

using namespace std;

ZAnimObject::ZAnimObject()
{
    mState = kNone;
    mpDestOverride = nullptr;
    mnTimeStamp = gTimer.GetElapsedTime();
    mbFullScreenDraw = false;
}

ZAnimObject::~ZAnimObject()
{
}

tRectList ZAnimObject::ComputeDirtyRects(const ZRect& rOldArea, const ZRect& rNewArea)
{

    tRectList dirtyList;

    ZRect rOverlap(rNewArea);
    rOverlap.Intersect(rOldArea);

    ZRect rDest(rOldArea);



    //                              rDest
//     lw      mw      rw     /
//  ---^-------^-------^---- /
//         |       |        |             
//    TL   |   T   |   TR   > th         
//         |       |        |              
//  -------+-------+--------|             
//         |       |        |              
//     L   |Overlap|   R    > mh             
//         |       |        |              
//  -------+-------+--------|             
//         |       |        |              
//    BL   |   B   |   BR   > bh 
//         |       |        |          






    int64_t lw = rOverlap.left - rDest.left;
    int64_t mw = rOverlap.Width();
    int64_t rw = rDest.right - rOverlap.right;

    int64_t th = rOverlap.top - rDest.top;
    int64_t mh = rOverlap.Height();
    int64_t bh = rDest.bottom - rOverlap.bottom;


    if (lw != 0)        // left three
    {
        if (th != 0)
        {
            // TL
            dirtyList.emplace_back(ZRect(rDest.left, rDest.top, rDest.left + lw, rDest.top + th));
        }

        if (mh != 0)
        {
            // L
            dirtyList.emplace_back(ZRect(rDest.left, rOverlap.top, rDest.left + lw, rOverlap.bottom));
        }

        if (bh != 0)
        {
            // BL
            dirtyList.emplace_back(ZRect(rDest.left, rOverlap.bottom, rOverlap.left, rDest.bottom));
        }
    }

    if (mw != 0)            // top and bottom two
    {
        if (th != 0)
        {
            // T
            dirtyList.emplace_back(ZRect(rOverlap.left, rDest.top, rOverlap.right, rDest.top + th));
        }

        if (bh != 0)
        {
            // B
            dirtyList.emplace_back(ZRect(rOverlap.left, rOverlap.bottom, rOverlap.right, rDest.bottom));
        }
    }

    if (rw != 0)        // right three
    {
        if (th != 0)
        {
            // TR
            dirtyList.emplace_back(ZRect(rOverlap.right, rDest.top, rDest.right, rOverlap.top));
        }

        if (mh != 0)
        {
            // R
            dirtyList.emplace_back(ZRect(rOverlap.right, rOverlap.top, rDest.right, rOverlap.bottom));
        }

        if (bh != 0)
        {
            // BR
            dirtyList.emplace_back(ZRect(rOverlap.right, rOverlap.bottom, rDest.right, rDest.bottom));
        }
    }

    return dirtyList;
}

ZAnimObject_StaticImage::ZAnimObject_StaticImage() : ZAnimObject()
{
};

bool ZAnimObject_StaticImage::Paint(ZBuffer* pDest)
{
    if (!mImage)
        return true;

    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();


    pRealDest->Blt(mImage.get(), mImage->GetArea(), mrDrawArea);

    return true;
}


ZAnimObject_TextMover::ZAnimObject_TextMover(ZGUI::Style _style) : ZAnimObject()
{
    mfX  = 0;
    mfY  = 0;
    mfDX = 0;

    mfDY = 0;
    mnStartAlpha = 0;
    mnEndAlpha = 0;
    mnRemainingAlphaFadeTime = 0;
    mbAlphaFading = false;
    mStyle = _style;
}


bool ZAnimObject_TextMover::Paint(ZBuffer* pDest)
{
    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();

    uint64_t nCurrentTime = gTimer.GetElapsedTime();
    int64_t nDeltaTime = nCurrentTime - mnTimeStamp;
    mnTimeStamp = nCurrentTime;

    double fXPixelsToMoveThisFrame = (mfDX * (double) nDeltaTime) / 1000.0f;
    double fYPixelsToMoveThisFrame = (mfDY * (double) nDeltaTime) / 1000.0f;

    mfX += fXPixelsToMoveThisFrame;
    mfY += fYPixelsToMoveThisFrame;

    int64_t nX = (int64_t) mfX;
    int64_t nY = (int64_t) mfY;

    int64_t nWidth = mrDrawArea.Width();
    int64_t nHeight = mrDrawArea.Height();

    mrDrawArea.Set(nX, nY, nX + nWidth, nY + nHeight);

    ZRect rBufferArea(pRealDest->GetArea());

    if (!rBufferArea.Overlaps(&mrDrawArea))    // moved off screen
    {
        mState = kFinished;
        return true;
    }
    if (mbAlphaFading)
    {
        mnRemainingAlphaFadeTime -= nDeltaTime;
        if (mnRemainingAlphaFadeTime <= 0)
        {
            mState = kFinished;
            return true;
        }

        ZASSERT(mnTotalFadeTime > 0);
        double fT = (double) (mnTotalFadeTime - mnRemainingAlphaFadeTime) / (double) mnTotalFadeTime;
        int64_t nAlpha = (int64_t) (mnStartAlpha + (mnEndAlpha - mnStartAlpha) * fT);

        ZGUI::Style useStyle(mStyle);

        useStyle.look.colTop = ARGB((uint8_t) nAlpha, ARGB_R(useStyle.look.colTop), ARGB_G(useStyle.look.colTop), ARGB_B(useStyle.look.colTop));
        useStyle.look.colBottom = ARGB((uint8_t) nAlpha, ARGB_R(useStyle.look.colBottom), ARGB_G(useStyle.look.colBottom), ARGB_B(useStyle.look.colBottom));
        useStyle.Font()->DrawText(pRealDest, msText, mrDrawArea, &useStyle.look);

        return true;
    }

    mStyle.Font()->DrawText(pRealDest, msText, mrDrawArea, &mStyle.look);

    return true;
}

void ZAnimObject_TextMover::SetText(const string& sText)
{
    msText = sText;

    int64_t nX = (int64_t) mfX;
    int64_t nY = (int64_t) mfY;

    mrDrawArea.Set(nX, nY, nX + mStyle.Font()->StringWidth(msText), nY + mStyle.Font()->Height());
}

void ZAnimObject_TextMover::SetLocation(int64_t nX, int64_t nY)
{
    mfX = (double) nX;
    mfY = (double) nY;

    mrDrawArea.Set(nX, nY, nX + mStyle.Font()->StringWidth(msText), nY + mStyle.Font()->Height());
}

void ZAnimObject_TextMover::SetPixelsPerSecond(double fDX, double fDY)
{
    mfDX = fDX;
    mfDY = fDY;
}

void ZAnimObject_TextMover::SetAlphaFade(int64_t nStartAlpha, int64_t nEndAlpha, int64_t nMilliseconds)
{
    ZASSERT(nMilliseconds > 0);

    mnStartAlpha = nStartAlpha;
    mnEndAlpha = nEndAlpha;
    mnTotalFadeTime = nMilliseconds;
    mnRemainingAlphaFadeTime = nMilliseconds;
    mbAlphaFading = true;
}



const int64_t kDefaultParticles = 100;
const int64_t kDefaultStreakSize = 50;
const double  kDefaultBrightness = 1.0f;
ZCEAnimObject_Sparkler::ZCEAnimObject_Sparkler() : ZAnimObject()
{
    mnParticles = kDefaultParticles;
    mnMaxStreakSize = kDefaultStreakSize;
    mfMaxBrightness = kDefaultBrightness;
    mpSourceBuffer = NULL;
    mnSourceColor = 0xffffffff;
}

bool ZCEAnimObject_Sparkler::Paint(ZBuffer* pDest)
{
    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();


    ProcessSparkles();

    uint32_t* pPixels = pRealDest->GetPixels();
    int64_t  nStride = pRealDest->GetArea().Width();
    const ZRect* pClip = &pRealDest->GetArea();
    for (tSparkleList::iterator it = mSparkleList.begin(); it != mSparkleList.end(); it++)
    {
        sSparkle& sparkle = *it;
        double fBrightness = sparkle.fBrightness;

        for (tPointList::iterator pointIt = sparkle.streakPoints.begin(); pointIt != sparkle.streakPoints.end(); pointIt++)
        {
            ZFPoint& point = *pointIt;

            int64_t nX = (int64_t) point.x;
            int64_t nY = (int64_t) point.y;
            if (pClip->PtInRect(nX, nY))
            {
                uint32_t* pBits = pPixels + nY * nStride + nX;
                uint8_t nB1 = (uint8_t) ((fBrightness) * 255.0f);
                *pBits = COL::AlphaBlend_AddAlpha(0x88882222, *pBits, nB1);
            }

            if (pClip->PtInRect(nX+1, nY))
            {
                uint32_t* pBits = pPixels + nY * nStride + nX+1;
                uint8_t nB1 = (uint8_t) ((fBrightness) * 255.0f);
                *pBits = COL::AlphaBlend_AddAlpha(0x88882222, *pBits, nB1);
            }

            if (pClip->PtInRect(nX-1, nY))
            {
                uint32_t* pBits = pPixels + nY * nStride + nX-1;
                uint8_t nB1 = (uint8_t) ((fBrightness) * 255.0f);
                *pBits = COL::AlphaBlend_AddAlpha(0x88882222, *pBits, nB1);
            }

            if (pClip->PtInRect(nX, nY-1))
            {
                uint32_t* pBits = pPixels + ((nY-1) * nStride) + nX;
                uint8_t nB1 = (uint8_t) ((fBrightness) * 255.0f);
                *pBits = COL::AlphaBlend_AddAlpha(0x88882222, *pBits, nB1);
            }

            if (pClip->PtInRect(nX, nY+1))
            {
                uint32_t* pBits = pPixels + ((nY+1) * nStride) + nX;
                uint8_t nB1 = (uint8_t) ((fBrightness) * 255.0f);
                *pBits = COL::AlphaBlend_AddAlpha(0x8800FFFF, *pBits, nB1);
            }

            fBrightness *= 0.998f;
        }

    }

    return true;
}

void ZCEAnimObject_Sparkler::SetSource(tZBufferPtr pSource, const ZRect& rBounds, uint32_t nSourceColor)
{
    mrBounds = rBounds;
    mnSourceColor = nSourceColor;
    mpSourceBuffer = pSource;
    ZASSERT(pSource);
    mState = kAnimating;
}

void ZCEAnimObject_Sparkler::CreateSparkle()
{
    sSparkle sparkle;
    sparkle.fBrightness = mfMaxBrightness;
    sparkle.fDX = RAND_DOUBLE(-1.0,1.0);
    sparkle.fDY = RAND_DOUBLE(-1.0,1.0);

    sparkle.nLife = RAND_U64(0, 49);

    ZFPoint newSparklePoint(-1.0f, -1.0f);

    const int64_t kMaxSparkleSearchIterations = 500;
    for (int64_t i = 0; i < kMaxSparkleSearchIterations; i++)
    {
        int64_t nRandX = RAND_I64(mrBounds.left, mrBounds.Width() - 1);
        int64_t nRandY = RAND_I64(mrBounds.top, mrBounds.Height() - 1);
        uint32_t nSourceCol = mpSourceBuffer->GetPixel(nRandX, nRandY);
        if ((nSourceCol & 0x00ffffff) == (mnSourceColor & 0x00ffffff))
        {
            newSparklePoint.x = (double) nRandX;
            newSparklePoint.y = (double) nRandY;
            break;
        }
    }

    if (newSparklePoint.x < 0)
    {
        ZDEBUG_OUT("Couldn't find a sparkle point.");
        return;
    }


    // A random head start.


    for (int64_t i = 0; i < mnMaxStreakSize; i++)
    {
        newSparklePoint.Offset(sparkle.fDX, sparkle.fDY);
        sparkle.streakPoints.push_front(newSparklePoint);
    }

    mSparkleList.push_back(sparkle);
}

void ZCEAnimObject_Sparkler::ProcessSparkles()
{
    {
        if (mSparkleList.size() < (uint32_t) mnParticles )
            CreateSparkle();
    }

    tSparkleList::iterator it;
    for (it = mSparkleList.begin(); it != mSparkleList.end(); it++)
    {
        sSparkle& sparkle = *it;

        sparkle.fBrightness *= 0.95f;

        sparkle.streakPoints.pop_back();

        ZFPoint newSparklePoint;
        tPointList::iterator pointIt = sparkle.streakPoints.begin();
        if (pointIt != sparkle.streakPoints.end())
        {
            newSparklePoint = *pointIt;
        }
        else
        {
            continue;
        }

        newSparklePoint.Offset(sparkle.fDX, sparkle.fDY);
        sparkle.fDY += .1f;     // gravity

        sparkle.streakPoints.push_front(newSparklePoint);
    }

    // Remove any sparkles that have gotten too dim.
    for (it = mSparkleList.begin(); it != mSparkleList.end();)
    {
        sSparkle& sparkle = *it;
        sparkle.nLife--;

        if (sparkle.nLife < 0 || sparkle.fBrightness < 0.09f)
        {
            tSparkleList::iterator nextIt = it;;
            nextIt++;
            mSparkleList.erase(it);

            it = nextIt;
            continue;
        }
        it++;
    }
}


ZAnimObject_TextPulser::ZAnimObject_TextPulser(ZGUI::Style _style) : ZAnimObject()
{
    mnMaxAlpha = 255;
    mnMinAlpha = 0;
    mfPeriod = 10.0;
    mStyle = _style;
}

bool ZAnimObject_TextPulser::Paint(ZBuffer* pDest)
{
    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();



    ZRect rBufferArea(pRealDest->GetArea());

    double pulse = 0.5 * (1.0 + (double) sin(((double) gTimer.GetElapsedTime()) / mfPeriod));
    int64_t nAlpha = (int64_t) ((double) mnMinAlpha + ((double)mnMaxAlpha - (double)mnMinAlpha) * pulse );


    ZGUI::Style useStyle(mStyle);

    useStyle.look.colTop = ARGB((uint8_t) nAlpha, ARGB_R(useStyle.look.colTop), ARGB_G(useStyle.look.colTop), ARGB_B(useStyle.look.colTop));
    useStyle.look.colBottom = ARGB((uint8_t)nAlpha, ARGB_R(useStyle.look.colBottom), ARGB_G(useStyle.look.colBottom), ARGB_B(useStyle.look.colBottom));
    useStyle.pos = ZGUI::C;


    mStyle.Font()->DrawTextParagraph(pRealDest, msText, mrDrawArea, &useStyle);
    mrLastDrawArea = mrDrawArea;
    return true;

}

void ZAnimObject_TextPulser::SetText(const string& sText)
{
    msText = sText;

    mrDrawArea.bottom = mrDrawArea.top + mStyle.Font()->Height();
    mrDrawArea.left   = mrDrawArea.left + mStyle.Font()->StringWidth(msText);
}

void ZAnimObject_TextPulser::SetPulse(int64_t nMinAlpha, int64_t nMaxAlpha, double fPeriod)
{ 
    mnMinAlpha = nMinAlpha;
    mnMaxAlpha = nMaxAlpha;
    mfPeriod = fPeriod;

    ZASSERT(mfPeriod > 0.0f);
}


ZAnimObject_BitmapShatterer::ZAnimObject_BitmapShatterer() : ZAnimObject()
{
    mpTexture = NULL;
}

ZAnimObject_BitmapShatterer::~ZAnimObject_BitmapShatterer()
{
}

void ZAnimObject_BitmapShatterer::SetBitmapToShatter(ZBuffer* pBufferToShatter, ZRect& rSrc, ZRect& rStartingDst, int64_t nSubdivisions)
{
    mrDrawArea = rStartingDst;
    CreateShatterListFromBuffer(pBufferToShatter, rSrc, nSubdivisions);

    ZRect rDst(0,0,rSrc.Width(),rSrc.Height());
    mpTexture.reset(new ZBuffer());
    mpTexture->Init(rSrc.Width(), rSrc.Height());

    for (int64_t y = 0; y < rSrc.Height(); y++)
    {
        for (int64_t x = 0; x < rSrc.Width(); x++)
        {
            mpTexture->SetPixel(x, y, pBufferToShatter->GetPixel(x + rSrc.left, y + rSrc.top));
        }
    }

    mState = kAnimating;
}

bool ZAnimObject_BitmapShatterer::Paint(ZBuffer* pDest)
{
    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();

    for (tShatterQuadList::iterator it = mShatterQuadList.begin(); it != mShatterQuadList.end(); it++)
    {
        cShatterQuad& quad = *it;
        cShatterQuad transformedQuad = quad;

        double fCenterX = (quad.mVertices[0].x + quad.mVertices[1].x)/2.0f;
        double fCenterY = (quad.mVertices[0].y + quad.mVertices[2].y)/2.0f;

        for (int64_t i = 0; i < 4; i++)
        {
            const double x(quad.mVertices[i].x - fCenterX);
            const double y(quad.mVertices[i].y - fCenterY);
            const double cosAngle(::cos(quad.fRotation));
            const double sinAngle(::sin(quad.fRotation));

            transformedQuad.mVertices[i].x = fCenterX + transformedQuad.fScale*(x*cosAngle - y*sinAngle);
            transformedQuad.mVertices[i].y = fCenterY + transformedQuad.fScale*(x*sinAngle + y*cosAngle);
        }

        const ZRect* pClip = &pRealDest->GetArea();
        mRasterizer.RasterizeWithAlpha(pRealDest, mpTexture.get(), transformedQuad.mVertices, pClip, 128);
    }

    Process(pRealDest->GetArea());

    return true;
}

void ZAnimObject_BitmapShatterer::Process(const ZRect& rBoundingArea)
{
    uint64_t nCurrentTime = gTimer.GetElapsedTime();
    int64_t nDeltaTime = nCurrentTime - mnTimeStamp;
    mnTimeStamp = nCurrentTime;

    double fTimeScale = ((double) nDeltaTime / 10.0);

    for (tShatterQuadList::iterator it = mShatterQuadList.begin(); it != mShatterQuadList.end();)
    {
        cShatterQuad& quad = *it;
        tShatterQuadList::iterator nextIt = it;
        nextIt++;

        ZRect rBounds = mRasterizer.GetBoundingRect(quad.mVertices);

        if (rBoundingArea.Overlaps(&rBounds) || quad.fScale < 0.01f)
        {
            if (quad.fdX == 0.0f && quad.fdY == 0.0f && quad.fdRotation == 0.0f && quad.fdScale == 0.0f)
            {
                if (RAND_PERCENT(10))
                {
                    quad.fdX = RAND_DOUBLE(-1.0,1.0);
                    quad.fdY = RAND_DOUBLE(-1.0, 1.0);
                    quad.fdRotation = RAND_DOUBLE(-0.1,0.1);
                    quad.fdScale = 0.998;
                }
            }
            else
            {
                quad.fRotation += quad.fdRotation * fTimeScale;
                quad.fdY += 0.02f * fTimeScale; // gravity

                quad.fScale *= quad.fdScale ;
            }

            for (int64_t i = 0; i < 4; i++)
            {
                quad.mVertices[i].x += quad.fdX * fTimeScale;
                quad.mVertices[i].y += quad.fdY * fTimeScale;
            }
        }
        else
        {
            mShatterQuadList.erase(it);
        }


        it = nextIt;
    }

    if (mShatterQuadList.empty())
    {
        mState = kFinished;
    }
}

void ZAnimObject_BitmapShatterer::CreateShatterListFromBuffer(ZBuffer* pBuffer, ZRect& /*rSrc*/, int64_t nSubdivisions)
{
    ZASSERT(pBuffer);

    mShatterQuadList.clear();

    double fQuadWidth = (double)mrDrawArea.Width() / (double) nSubdivisions;
    double fQuadHeight = (double)mrDrawArea.Height() / (double) nSubdivisions;

    double fUQuad = 1.0f / nSubdivisions;

    for (int64_t y = 0; y < nSubdivisions; y++)
    {
        double fVTop = y * fUQuad;
        double fVBottom = (y+1) * fUQuad;

        for (int64_t x = 0; x < nSubdivisions; x++)
        {
            double fULeft = x * fUQuad;
            double fURight = (x+1) * fUQuad;

            cShatterQuad newPixel;
            newPixel.mVertices[0].x = mrDrawArea.left + x * fQuadWidth;
            newPixel.mVertices[0].y = mrDrawArea.top + y * fQuadHeight;
            newPixel.mVertices[0].u = fULeft;
            newPixel.mVertices[0].v = fVTop;

            newPixel.mVertices[1].x = mrDrawArea.left + (x+1) * fQuadWidth;
            newPixel.mVertices[1].y = mrDrawArea.top + y * fQuadHeight;
            newPixel.mVertices[1].u = fURight;
            newPixel.mVertices[1].v = fVTop;

            newPixel.mVertices[2].x = mrDrawArea.left + (x+1) * fQuadWidth;
            newPixel.mVertices[2].y = mrDrawArea.top + (y+1) * fQuadHeight;
            newPixel.mVertices[2].u = fURight;
            newPixel.mVertices[2].v = fVBottom;

            newPixel.mVertices[3].x = mrDrawArea.left + x * fQuadWidth;
            newPixel.mVertices[3].y = mrDrawArea.top + (y+1) * fQuadHeight;
            newPixel.mVertices[3].u = fULeft;
            newPixel.mVertices[3].v = fVBottom;

            mShatterQuadList.push_back(newPixel);
        }
    }
}


ZAnimObject_Transformer::ZAnimObject_Transformer(ZTransformable* pTransformable) : ZAnimObject()
{
    mpTransformer = pTransformable;
}

ZAnimObject_Transformer::~ZAnimObject_Transformer()
{
    if (mpTransformer)
    {
        mpTransformer->EndTransformation();
        mState = kFinished;
        mpTransformer = NULL;
    }
}


bool ZAnimObject_Transformer::Paint(ZBuffer* pDest)
{
    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();
   
    if (mpTransformer)
    {
        if (mpTransformer->GetState() == ZTransformable::kFinished)
        {
            mState = kFinished;
            mpTransformer = NULL;
        }
    }
    return true;
}

ZAnimObject_TransformingImage::ZAnimObject_TransformingImage(tZBufferPtr pImage, tZBufferPtr pBackground, ZRect* pDrawArea)
{
    ZASSERT(pImage);

    mbFullScreenDraw = false;

    if (pDrawArea)
        mrDrawArea.Set(*pDrawArea);
    else
        mrDrawArea = pImage->GetArea();

    ZTransformable::Init(mrDrawArea);
    mpImage = pImage;


    mpBackground = pBackground;
#ifdef _DEBUG
    Sprintf(msDebugName, "TransformingImage:%d x %d", mpImage->GetArea().Width(), mpImage->GetArea().Height());
#endif
}

ZAnimObject_TransformingImage::~ZAnimObject_TransformingImage()
{
}

bool ZAnimObject_TransformingImage::Paint(ZBuffer* pDest)
{
    ZBuffer* pRealDest = pDest;
    if (mpDestOverride)
        pRealDest = mpDestOverride.get();

    tRectList dirtyRects;
    if (mTransformState == ZTransformable::kFinished)
    {
        mState = ZAnimObject::kFinished;
        mrDrawArea = mBounds;
    }
    else
    {
        // The transform is not square, so it needs a working buffer.
        if (!mpWorkingBuffer)
        {
            mpWorkingBuffer.reset(new ZBuffer());

            ZRect r(mpBackground ? mpBackground->GetArea() : grFullArea);
            mpWorkingBuffer->Init(r.Width(), r.Height());
        }

        if (mbFullScreenDraw)
        {
            assert(mpWorkingBuffer && mpBackground && mpWorkingBuffer->GetArea() == grFullArea && mpBackground->GetArea() == grFullArea);
            mpWorkingBuffer->CopyPixels(mpBackground.get());
            gRasterizer.RasterizeWithAlpha(mpWorkingBuffer.get(), mpImage.get(), mVerts, nullptr, mCurTransform.mnAlpha);
            gpGraphicSystem->GetScreenBuffer()->CopyPixels(mpWorkingBuffer.get());
            return true;
        }
        else
        {
            // Draws straight to the screen buffer.
            bool bFirstDraw = false;
            if (mrLastDrawArea.Area() == 0)
                bFirstDraw = true;

            mrLastDrawArea = mrDrawArea;
            mrDrawArea = mBounds;

            if (bFirstDraw)
                mrLastDrawArea = mrDrawArea;

            if (mCurTransform.mScale == 1.0 && mCurTransform.mRotation == 0 && mCurTransform.mnAlpha > 0xf0)
            {
                if (pRealDest)
                    pRealDest->Blt(mpImage.get(), mpImage->GetArea(), mrDrawArea);
                else
                    gpGraphicSystem->GetScreenBuffer()->RenderBuffer(mpImage.get(), mpImage->GetArea(), mrDrawArea);
            }
            else
            {
                if (mpBackground)
                    mpWorkingBuffer->CopyPixels(mpBackground.get());

                gRasterizer.RasterizeWithAlpha(mpWorkingBuffer.get(), mpImage.get(), mVerts, nullptr, mCurTransform.mnAlpha);
                pRealDest->Blt(mpWorkingBuffer.get(), mBounds, mBounds);
            }
        }
    }

    dirtyRects = ComputeDirtyRects(mrLastDrawArea, mrDrawArea);

    for (auto& r : dirtyRects)
    {
        gpGraphicSystem->GetScreenBuffer()->RenderBuffer(mpBackground.get(), r, r);
    }

    return true;
}


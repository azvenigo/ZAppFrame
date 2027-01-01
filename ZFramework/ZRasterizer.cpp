#include "ZRasterizer.h"
#include "ZTypes.h"
#include <algorithm>
#include <future>

uint64_t    ZRasterizer::mnProcessedVertices;   // for debugging
uint64_t    ZRasterizer::mnDrawnPixels;
uint64_t    ZRasterizer::mnTimeStamp;
uint64_t    ZRasterizer::mnPeakProcessedVertices;
uint64_t    ZRasterizer::mnPeakDrawnPixels;

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


bool ZRasterizer::FindScanlineIntersection(double fScanY, ZUVVertex& v1, ZUVVertex& v2, ZUVVertex& vIntersection)
{
    // if the segment is entirely above or below the scanline, no intersection
    if (v1.y < fScanY && v2.y < fScanY ||
        v1.y > fScanY && v2.y > fScanY)
        return false;

    // If the line is horizontal
    if (v1.y == v2.y)
        return false;

    vIntersection.y = fScanY;

    // if the line is vertical
    if (v1.x == v2.x)
    {
        vIntersection.x = v1.x;
    }
    else
    {
        double fSlope = (double)((v1.y - v2.y)/(v1.x - v2.x));       // where the segment crosses the scanline
        vIntersection.x = (v2.x + (fScanY-v2.y)/fSlope);
    }

    double fT = (vIntersection.y - v1.y)/(v2.y - v1.y);

    vIntersection.u = v1.u + (v2.u - v1.u)*fT;
    vIntersection.v = v1.v + (v2.v - v1.v)*fT;

    return true;
}

bool ZRasterizer::FindScanlineIntersection(double fScanY, ZColorVertex& v1, ZColorVertex& v2, ZColorVertex& vIntersection)
{
    // if the segment is entirely above or below the scanline, no intersection
    if (v1.y < fScanY && v2.y < fScanY ||
        v1.y > fScanY && v2.y > fScanY)
        return false;

    // If the line is horizontal
    if (v1.y == v2.y)
        return false;

    vIntersection.y = fScanY;

    // if the line is vertical
    if (v1.x == v2.x)
    {
        vIntersection.x = v1.x;
    }
    else
    {
        double fSlope = (double)((v1.y - v2.y) / (v1.x - v2.x));       // where the segment crosses the scanline
        vIntersection.x = (v2.x + (fScanY - v2.y) / fSlope);
    }

    double fT = (vIntersection.y - v1.y) / (v2.y - v1.y);

    double fA1 = (double)ARGB_A(v1.mColor);
    double fR1 = (double)ARGB_R(v1.mColor);
    double fG1 = (double)ARGB_G(v1.mColor);
    double fB1 = (double)ARGB_B(v1.mColor);

    double fA2 = (double)ARGB_A(v2.mColor);
    double fR2 = (double)ARGB_R(v2.mColor);
    double fG2 = (double)ARGB_G(v2.mColor);
    double fB2 = (double)ARGB_B(v2.mColor);

    double fA = fA1 + (fA2 - fA1) * fT;
    double fR = fR1 + (fR2 - fR1) * fT;
    double fG = fG1 + (fG2 - fG1) * fT;
    double fB = fB1 + (fB2 - fB1) * fT;

    vIntersection.mColor = ARGB((uint32_t)fA, (uint32_t)fR, (uint32_t)fG, (uint32_t)fB);

    return true;
}


inline void ZRasterizer::SetupRasterization(ZBuffer* pDestination, tColorVertexArray& vertexArray, ZRect& rDest, const ZRect* pClip, double& fClipLeft, double& fClipRight, int64_t& nTopScanline, int64_t& nBottomScanline)
{
    ZASSERT(pDestination);

    if (pClip)
        rDest.Intersect(*pClip);

    nTopScanline = rDest.bottom;            // start at the bottom and work up
    nBottomScanline = rDest.top;            // start at the top and work down
    int64_t nNumVertices = vertexArray.size();

    for (int nVertexIndex = 0; nVertexIndex < nNumVertices; nVertexIndex++)
    {
        ZColorVertex& vertex = vertexArray[nVertexIndex];

        int64_t nY = (int64_t)(vertex.y + 0.5);
        if (nY <= nTopScanline)
            nTopScanline = nY;
        if (nY > nBottomScanline)
            nBottomScanline = nY;
    }

    if (nTopScanline < rDest.top)
        nTopScanline = rDest.top;
    if (nBottomScanline > rDest.bottom)
        nBottomScanline = rDest.bottom;

    fClipLeft = (double)rDest.left;
    fClipRight = (double)rDest.right;
}


inline void ZRasterizer::SetupRasterization(ZBuffer* pDestination, tUVVertexArray& vertexArray, ZRect& rDest, const ZRect* pClip, double& fClipLeft, double& fClipRight, int64_t& nTopScanline, int64_t& nBottomScanline)
{
    ZASSERT(pDestination);

    if (pClip)
        rDest.Intersect(*pClip);

    nTopScanline = rDest.bottom;            // start at the bottom and work up
    nBottomScanline = rDest.top;            // start at the top and work down
    int64_t nNumVertices = vertexArray.size();

    for (int nVertexIndex = 0; nVertexIndex < nNumVertices; nVertexIndex++)
    {
        ZUVVertex& vertex = vertexArray[nVertexIndex];

        int64_t nY = (int64_t) (vertex.y + 0.5);
        if (nY <= nTopScanline)
            nTopScanline = nY;
        if (nY > nBottomScanline)
            nBottomScanline = nY;
    }

    if (nTopScanline < rDest.top)
        nTopScanline = rDest.top;
    if (nBottomScanline > rDest.bottom)
        nBottomScanline = rDest.bottom;

    fClipLeft = (double) rDest.left;
    fClipRight = (double) rDest.right;
}

inline void ZRasterizer::SetupScanline(double fScanLine, double& fClipLeft, double& fClipRight, ZUVVertex& scanLineMin, ZUVVertex& scanLineMax, tUVVertexArray& vertexArray, double& fScanLineLength, double& fTextureU, double& fTextureV, double& fTextureDX, double& fTextureDV)
{
    // The leftmost and rightmost crossings on the scanline.
    scanLineMin.x = fClipRight;
    scanLineMin.y = fScanLine;

    scanLineMax.x = fClipLeft;
    scanLineMax.y = fScanLine;

    int64_t nNumVertices = vertexArray.size();

    for (int nVertexIndex = 0; nVertexIndex < nNumVertices; nVertexIndex++)
    {
        ZUVVertex& v1 = vertexArray[nVertexIndex];
        ZUVVertex v2;
        if (nVertexIndex < nNumVertices-1)
            v2 = vertexArray[nVertexIndex+1];
        else
            v2 = vertexArray[0];

        ZUVVertex vIntersection;
        if (FindScanlineIntersection(fScanLine, v1, v2, vIntersection))
        {
            // the leftmost crossing so far, its texture coords lerped along the segment
            if (vIntersection.x < scanLineMin.x)
                scanLineMin = vIntersection;
            // the rightmost crossing so far, its texture coords lerped along the segment
            if (vIntersection.x > scanLineMax.x)
                scanLineMax = vIntersection;
        }
        else if (v1.y == v2.y && (int64_t) v1.y == (int64_t) fScanLine)
        {
            if (v1.x < v2.x)
            {
                scanLineMin = v1;
                scanLineMax = v2;
            }
            else
            {
                scanLineMin = v2;
                scanLineMax = v1;
            }
        }
    }

    // Clip left?
    if (scanLineMin.x < fClipLeft)
    {
        double fAmountToClip = fClipLeft - scanLineMin.x;
        double fT = (scanLineMax.x - scanLineMin.x)/fAmountToClip;

        scanLineMin.x = fClipLeft;
        scanLineMin.u = scanLineMin.u + (scanLineMax.u-scanLineMin.u)/fT;
        scanLineMin.v = scanLineMin.v + (scanLineMax.v-scanLineMin.v)/fT;
    }

    // Clip right?
    if (scanLineMax.x > fClipRight)
    {
        double fAmountToClip = scanLineMax.x - fClipRight;
        double fT = (scanLineMax.x - scanLineMin.x)/fAmountToClip;

        scanLineMax.x = fClipRight;
        scanLineMax.u = scanLineMax.u - (scanLineMax.u-scanLineMin.u)/fT;
        scanLineMax.v = scanLineMax.v - (scanLineMax.v-scanLineMin.v)/fT;
    }


    // Texture step per pixel across the scanline.
    fScanLineLength = ((double) scanLineMax.x - (double) scanLineMin.x);

    fTextureU = scanLineMin.u;
    fTextureV = scanLineMin.v;
    fTextureDX = (scanLineMax.u - scanLineMin.u)/fScanLineLength;
    fTextureDV = (scanLineMax.v - scanLineMin.v)/fScanLineLength;
}


inline void ZRasterizer::SetupScanline(double fScanLine, double& fClipLeft, double& fClipRight, ZColorVertex& scanLineMin, ZColorVertex& scanLineMax, tColorVertexArray& vertexArray, double& fScanLineLength, double& fA, double& fR, double& fG, double& fB, double& fDA, double& fDR, double& fDG, double& fDB)
{
    // The leftmost and rightmost crossings on the scanline.
    scanLineMin.x = fClipRight;
    scanLineMin.y = fScanLine;

    scanLineMax.x = fClipLeft;
    scanLineMax.y = fScanLine;

    double fA1 = (double)ARGB_A(scanLineMin.mColor);
    double fR1 = (double)ARGB_R(scanLineMin.mColor);
    double fG1 = (double)ARGB_G(scanLineMin.mColor);
    double fB1 = (double)ARGB_B(scanLineMin.mColor);

    double fA2 = (double)ARGB_A(scanLineMax.mColor);
    double fR2 = (double)ARGB_R(scanLineMax.mColor);
    double fG2 = (double)ARGB_G(scanLineMax.mColor);
    double fB2 = (double)ARGB_B(scanLineMax.mColor);




    int64_t nNumVertices = vertexArray.size();

    for (int nVertexIndex = 0; nVertexIndex < nNumVertices; nVertexIndex++)
    {
        ZColorVertex& v1 = vertexArray[nVertexIndex];
        ZColorVertex v2;
        if (nVertexIndex < nNumVertices - 1)
            v2 = vertexArray[nVertexIndex + 1];
        else
            v2 = vertexArray[0];

        ZColorVertex vIntersection;
        if (FindScanlineIntersection(fScanLine, v1, v2, vIntersection))
        {
            // the leftmost crossing so far, its color lerped along the segment
            if (vIntersection.x < scanLineMin.x)
                scanLineMin = vIntersection;
            // the rightmost crossing so far, its color lerped along the segment
            if (vIntersection.x > scanLineMax.x)
                scanLineMax = vIntersection;
        }
        else if (v1.y == v2.y && (int64_t)v1.y == (int64_t)fScanLine)
        {
            if (v1.x < v2.x)
            {
                scanLineMin = v1;
                scanLineMax = v2;
            }
            else
            {
                scanLineMin = v2;
                scanLineMax = v1;
            }
        }
    }

    // Clip left?
    if (scanLineMin.x < fClipLeft)
    {
        double fAmountToClip = fClipLeft - scanLineMin.x;
        double fT = (scanLineMax.x - scanLineMin.x) / fAmountToClip;

        scanLineMin.x = fClipLeft;

        double fA = fA1 + (fA2 - fA1) / fT;
        double fR = fR1 + (fR2 - fR1) / fT;
        double fG = fG1 + (fG2 - fG1) / fT;
        double fB = fB1 + (fB2 - fB1) / fT;

        scanLineMin.mColor = ARGB((uint32_t)fA, (uint32_t)fR, (uint32_t)fG, (uint32_t)fB);
    }

    // Clip right?
    if (scanLineMax.x > fClipRight)
    {
        double fAmountToClip = scanLineMax.x - fClipRight;
        double fT = (scanLineMax.x - scanLineMin.x) / fAmountToClip;

        scanLineMax.x = fClipRight;

        double fA = fA2 - (fA2 - fA1) / fT;
        double fR = fR2 - (fR2 - fR1) / fT;
        double fG = fG2 - (fG2 - fG1) / fT;
        double fB = fB2 - (fB2 - fB1) / fT;

        scanLineMax.mColor = ARGB((uint32_t)fA, (uint32_t)fR, (uint32_t)fG, (uint32_t)fB);

    }


    // Color step per pixel across the scanline.
    fScanLineLength = ((double)scanLineMax.x - (double)scanLineMin.x);

    fA = (double)ARGB_A(scanLineMin.mColor);
    fR = (double)ARGB_R(scanLineMin.mColor);
    fG = (double)ARGB_G(scanLineMin.mColor);
    fB = (double)ARGB_B(scanLineMin.mColor);

    fDA = ((double)ARGB_A(scanLineMax.mColor) - (double)ARGB_A(scanLineMin.mColor)) / fScanLineLength;
    fDR = ((double)ARGB_R(scanLineMax.mColor) - (double)ARGB_R(scanLineMin.mColor)) / fScanLineLength;
    fDG = ((double)ARGB_G(scanLineMax.mColor) - (double)ARGB_G(scanLineMin.mColor)) / fScanLineLength;
    fDB = ((double)ARGB_B(scanLineMax.mColor) - (double)ARGB_B(scanLineMin.mColor)) / fScanLineLength;
}


// Every edge level with one texture row or plumb with one texture column: no rotation, and neither shear nor
// quarter turn in the texture. Each scanline then takes its pixels from the same columns.
static bool IsUpright(const tUVVertexArray& verts)
{
    if (verts.size() != 4)
        return false;
    for (size_t i = 0; i < 4; i++)
    {
        const ZUVVertex& a = verts[i];
        const ZUVVertex& b = verts[(i + 1) % 4];
        if (!(a.y == b.y && a.v == b.v) && !(a.x == b.x && a.u == b.u))
            return false;
    }
    return true;
}

bool ZRasterizer::RasterizeWithAlpha(ZBuffer* pDestination, ZBuffer* pTexture, tUVVertexArray& vertexArray, const ZRect* pClip, uint8_t nAlpha)
{
    if (nAlpha < 8)
        return true;

    ZRect rDest = pDestination->GetArea();
    int64_t nDestStride = pDestination->GetArea().Width();
    double fTextureW = (double) pTexture->GetArea().Width() - 0.5;
    double fTextureH = (double) pTexture->GetArea().Height() - 0.5;
    uint32_t* pSourcePixels = pTexture->GetPixels();
    int64_t nTextureStride = pTexture->GetArea().Width();
    double fClipLeft;
    double fClipRight;
    int64_t nTopScanLine;
    int64_t nBottomScanLine;

    ZASSERT(pDestination->GetPixels() != nullptr);
    SetupRasterization(pDestination, vertexArray, rDest, pClip, fClipLeft, fClipRight, nTopScanLine, nBottomScanLine);

    // The common case, a photo neither turned nor faded: the columns are worked out once, and the rows copied,
    // on a few threads if there is enough of it. Copying also keeps white white; blending at 255 loses a level.
    if (nAlpha == 255 && nBottomScanLine > nTopScanLine && IsUpright(vertexArray))
    {
        struct Line { int64_t nX, nPixels; double fU, fV, fDU; };
        auto LineAt = [&](int64_t nScanLine)
        {
            ZUVVertex lineMin, lineMax;
            double fLength, fDV;
            Line line;
            SetupScanline((double)nScanLine, fClipLeft, fClipRight, lineMin, lineMax, vertexArray, fLength, line.fU, line.fV, line.fDU, fDV);
            line.nX = (int64_t)lineMin.x;
            line.nPixels = (int64_t)lineMax.x - line.nX;
            return line;
        };
        auto ColumnsOf = [fTextureW](const Line& line, std::vector<int32_t>& columns)
        {
            columns.resize((size_t)std::max<int64_t>(0, line.nPixels));
            double fU = line.fU;
            for (int32_t& nColumn : columns)
            {
                nColumn = (int32_t)(fU * fTextureW);
                fU += line.fDU;
            }
        };

        const Line first = LineAt((nTopScanLine + nBottomScanLine) / 2);
        std::vector<int32_t> shared;
        ColumnsOf(first, shared);

        auto Rows = [&](int64_t nFrom, int64_t nTo)
        {
            std::vector<int32_t> own;
            for (int64_t nScanLine = nFrom; nScanLine < nTo; nScanLine++)
            {
                const Line line = LineAt(nScanLine);
                if (line.nPixels <= 0)
                    continue;
                const bool bShared = line.nPixels == first.nPixels && line.fU == first.fU && line.fDU == first.fDU;
                if (!bShared)
                    ColumnsOf(line, own);
                const int32_t* pColumns = bShared ? shared.data() : own.data();
                const int64_t nCount = line.nPixels;
                const uint32_t* pSource = pSourcePixels + (int64_t)(line.fV * fTextureH) * nTextureStride;
                uint32_t* pDest = pDestination->GetPixels() + nScanLine * nDestStride + line.nX;
                ZASSERT(line.nX + nCount <= rDest.right);

                // The destination's alpha stays as it is, and a clear source pixel leaves it all alone.
                if (pColumns[nCount - 1] - pColumns[0] == nCount - 1)
                {
                    // Actual size: the columns follow one another.
                    pSource += pColumns[0];
                    uint32_t nAll = 0xff000000;
                    for (int64_t i = 0; i < nCount; i++)
                        nAll &= pSource[i];
                    if (nAll == 0xff000000)
                    {
                        for (int64_t i = 0; i < nCount; i++)
                            pDest[i] = (pDest[i] & 0xff000000) | (pSource[i] & 0x00ffffff);
                        continue;
                    }
                    for (int64_t i = 0; i < nCount; i++)
                    {
                        if (pSource[i] >> 24)
                            pDest[i] = (pDest[i] & 0xff000000) | (pSource[i] & 0x00ffffff);
                    }
                    continue;
                }
                for (int64_t i = 0; i < nCount; i++)
                {
                    const uint32_t nCol = pSource[pColumns[i]];
                    if (nCol >> 24)
                        pDest[i] = (pDest[i] & 0xff000000) | (nCol & 0x00ffffff);
                }
            }
        };

        const int64_t nRows = nBottomScanLine - nTopScanLine;
        const int64_t nParts = nRows * first.nPixels < 256 * 1024 ? 1 : std::min<int64_t>({ 4, nRows, (int64_t)renderPool.num_workers() + 1 });
        std::vector<std::future<void>> parts;
        for (int64_t i = 1; i < nParts; i++)
            parts.push_back(renderPool.enqueue([&Rows, nTopScanLine, nRows, nParts, i]() { Rows(nTopScanLine + nRows * i / nParts, nTopScanLine + nRows * (i + 1) / nParts); }));
        Rows(nTopScanLine, nTopScanLine + nRows / nParts);
        for (std::future<void>& part : parts)
            part.get();

        mnDrawnPixels += nRows * std::max<int64_t>(0, first.nPixels);
        mnProcessedVertices += vertexArray.size();
        return true;
    }

    for (int64_t nScanLine = nTopScanLine; nScanLine < nBottomScanLine; nScanLine++)
    {
        ZUVVertex scanLineMin;
        ZUVVertex scanLineMax;

        double fScanLineLength;

        double fTextureU;
        double fTextureV;
        double fTextureDX;
        double fTextureDV;

        SetupScanline((double) nScanLine, fClipLeft, fClipRight, scanLineMin, scanLineMax, vertexArray, fScanLineLength, fTextureU, fTextureV, fTextureDX, fTextureDV);

        int64_t nStartX = (int64_t) scanLineMin.x;
        int64_t nScanLinePixels = (int64_t) scanLineMax.x - (int64_t) scanLineMin.x;
        uint32_t* pDestPixels = pDestination->GetPixels() + nScanLine*nDestStride + nStartX;

        ZASSERT(nStartX + nScanLinePixels <= rDest.right);

        ZASSERT(pDestination->GetPixels() != nullptr);

        for (int64_t nCount = 0; nCount < nScanLinePixels; nCount++)
        {
            int64_t nTextureX = (int64_t) (fTextureU * fTextureW);
            int64_t nTextureY = (int64_t) (fTextureV * fTextureH);
            uint32_t nSourceCol = *(pSourcePixels + nTextureY*nTextureStride + nTextureX);
            if (ARGB_A(nSourceCol) > 0)
                *pDestPixels = COL::AlphaBlend_Col2Alpha(nSourceCol, *pDestPixels, nAlpha);
            pDestPixels++;
            fTextureU += fTextureDX;
            fTextureV += fTextureDV;
        }

        mnDrawnPixels += nScanLinePixels;
    }

    mnProcessedVertices += vertexArray.size();
    return true;
}




uint32_t ZRasterizer::SampleTexture_ZoomedIn(ZBuffer* pTexture, double fTexturePixelU, double fTexturePixelV, double fTexturePixelDU, double fTexturePixelDV, uint32_t nSampleSubdivisions)
{
    uint32_t* pSourcePixels = pTexture->GetPixels();
    int64_t nTextureStride = pTexture->GetArea().Width();
    double fTextureW = (double)pTexture->GetArea().Width() - 1.0;
    double fTextureH = (double)pTexture->GetArea().Height() - 1.0;








    double fSubPixelDU = (1.0 / fTextureW) / (double)nSampleSubdivisions;
    double fSubPixelDV = (1.0 / fTextureH) / (double)nSampleSubdivisions;

    uint64_t nFinalA = 0;
    uint64_t nFinalR = 0;
    uint64_t nFinalG = 0;
    uint64_t nFinalB = 0;

    double fSampleV = fTexturePixelV;
    for (uint32_t y = 0; y < nSampleSubdivisions; y++)



    {
        double fSampleU = fTexturePixelU;
        for (uint32_t x = 0; x < nSampleSubdivisions; x++)
        {





            int64_t nTextureX = (int64_t)(fSampleU * fTextureW);
            int64_t nTextureY = (int64_t)(fSampleV * fTextureH);


            uint32_t nSourceCol = *(pSourcePixels + nTextureY * nTextureStride + nTextureX);


            nFinalA += ARGB_A(nSourceCol);
            nFinalR += ARGB_R(nSourceCol);
            nFinalG += ARGB_G(nSourceCol);
            nFinalB += ARGB_B(nSourceCol);

            fSampleU += fSubPixelDU;
        }
        fSampleV += fSubPixelDV;
    }


    uint32_t nSamples = nSampleSubdivisions * nSampleSubdivisions;
    uint32_t nFinalCol = ARGB((uint32_t)(nFinalA / nSamples), (uint32_t)(nFinalR / nSamples), (uint32_t)(nFinalG / nSamples), (uint32_t)(nFinalB / nSamples));






    return nFinalCol;
}

uint32_t ZRasterizer::SampleTexture_ZoomedOut(ZBuffer* pTexture, double fTexturePixelU, double fTexturePixelV, double fTexturePixelDU, double fTexturePixelDV, uint32_t nSampleSubdivisions)
{
    uint32_t* pSourcePixels = pTexture->GetPixels();
    int64_t nTextureStride = pTexture->GetArea().Width();
    double fTextureW = (double)pTexture->GetArea().Width()-1.0;
    double fTextureH = (double)pTexture->GetArea().Height()-1.0;


    double fSubDU = fTexturePixelDU / (double)nSampleSubdivisions;
    double fSubDV = fTexturePixelDV / (double)nSampleSubdivisions;

    double fSubDUy = -fSubDV;
    double fsubDVy = fSubDU;


    uint64_t nFinalA = 0;
    uint64_t nFinalR = 0;
    uint64_t nFinalG = 0;
    uint64_t nFinalB = 0;

    double minIndex = (-(double)nSampleSubdivisions)/2.0;
    double maxIndex = (double)nSampleSubdivisions/2.0;

    uint32_t nSamples = 0;
    for (double y = minIndex; y < maxIndex; y += 1.0)
    {
        for (double x = minIndex; x < maxIndex; x += 1.0)
        {
            double fSampleU = fTexturePixelU + x * fSubDU;
            double fSampleV = fTexturePixelV + y * fSubDV;

            if (fSampleU < 0.0 || fSampleU > 1.0 || fSampleV < 0.0 || fSampleV > 1.0)
                continue;

            // UV to integer texel
            int64_t nTextureX = (int64_t)(fSampleU * fTextureW);
            int64_t nTextureY = (int64_t)(fSampleV * fTextureH);

            uint32_t nSourceCol = *(pSourcePixels + nTextureY * nTextureStride + nTextureX);

            nFinalA += ARGB_A(nSourceCol);
            nFinalR += ARGB_R(nSourceCol);
            nFinalG += ARGB_G(nSourceCol);
            nFinalB += ARGB_B(nSourceCol);
            nSamples++;
        }
    }

    // Every sub-sample fell outside the texture. Alpha 0 is a pixel the caller leaves alone.
    if (nSamples == 0)
        return 0;

    uint32_t nFinalCol = ARGB(
        (uint32_t)(nFinalA / nSamples),
        (uint32_t)(nFinalR / nSamples),
        (uint32_t)(nFinalG / nSamples),
        (uint32_t)(nFinalB / nSamples)
    );

    return nFinalCol;
}

bool ZRasterizer::MultiSampleRasterizeRange(ZBuffer* pTexture, ZBuffer* pDestination, int64_t nTop, int64_t nBottom, double fClipLeft, double fClipRight, tUVVertexArray& vertexArray, bool isZoomedIn, uint32_t nSubsamples, uint8_t nAlpha)
{
    for (int64_t nScanLine = nTop; nScanLine < nBottom; nScanLine++)
    {
        ZUVVertex scanLineMin;
        ZUVVertex scanLineMax;

        double fScanLineLength;

        double fTextureU;
        double fTextureV;
        double fTextureDU;
        double fTextureDV;

        SetupScanline((double)nScanLine, fClipLeft, fClipRight, scanLineMin, scanLineMax, vertexArray, fScanLineLength, fTextureU, fTextureV, fTextureDU, fTextureDV);

        int64_t nStartX = (int64_t)scanLineMin.x;
        int64_t nScanLinePixels = (int64_t)scanLineMax.x - (int64_t)scanLineMin.x;
        int64_t nDestStride = pDestination->GetArea().Width();
        uint32_t* pDestPixels = pDestination->GetPixels() + nScanLine * nDestStride + nStartX;

        ZASSERT(pDestination->GetPixels() != nullptr);


        if (isZoomedIn)
        {
            for (int64_t nCount = 0; nCount < nScanLinePixels; nCount++)
            {
                uint32_t nSampled = SampleTexture_ZoomedIn(pTexture, fTextureU, fTextureV, fTextureDU, fTextureDV, nSubsamples);
                if (ARGB_A(nSampled) > 0)
                    *pDestPixels = COL::AlphaBlend_Col2Alpha(nSampled, *pDestPixels, nAlpha);
                pDestPixels++;
                fTextureU += fTextureDU;
                fTextureV += fTextureDV;
            }
        }
        else
        {
            for (int64_t nCount = 0; nCount < nScanLinePixels; nCount++)
            {
                uint32_t nSampled = SampleTexture_ZoomedOut(pTexture, fTextureU, fTextureV, fTextureDU, fTextureDV, nSubsamples);
                if (ARGB_A(nSampled) > 0)
                    *pDestPixels = COL::AlphaBlend_Col2Alpha(nSampled, *pDestPixels, nAlpha);
                pDestPixels++;
                fTextureU += fTextureDU;
                fTextureV += fTextureDV;
            }
        }

        mnDrawnPixels += nScanLinePixels;
    }

    return true;
}

bool ZRasterizer::MultiSampleRasterizeWithAlpha(ZBuffer* pDestination, ZBuffer* pTexture, tUVVertexArray& vertexArray, const ZRect* pClip, uint32_t nSubsamples, uint8_t nAlpha)
{
    if (nAlpha < 8)
        return true;

    ZRect rDest = pDestination->GetArea();
    int64_t nDestStride = pDestination->GetArea().Width();
    double fTextureW = (double)pTexture->GetArea().Width() - 0.5;
    double fTextureH = (double)pTexture->GetArea().Height() - 0.5;
    uint32_t* pSourcePixels = pTexture->GetPixels();
    int64_t nTextureStride = pTexture->GetArea().Width();
    double fClipLeft;
    double fClipRight;
    int64_t nTopScanLine;
    int64_t nBottomScanLine;

    ZASSERT(pDestination->GetPixels() != nullptr);
    SetupRasterization(pDestination, vertexArray, rDest, pClip, fClipLeft, fClipRight, nTopScanLine, nBottomScanLine);


    float screenDist = (float)sqrt(
        pow(vertexArray[0].x - vertexArray[1].x, 2) +
        pow(vertexArray[0].y - vertexArray[1].y, 2)
    );

    float textureDist = (float)fTextureW * (float)sqrt(
        pow(vertexArray[0].u - vertexArray[1].u, 2) +
        pow(vertexArray[0].v - vertexArray[1].v, 2)
    );

    bool isZoomedIn = (screenDist > textureDist);

    int64_t threadCount = renderPool.num_workers();
    int64_t scanLinesPerThread = (nBottomScanLine - nTopScanLine) / threadCount;

    std::vector< std::shared_future<bool> > threadRenderResults;

    for (uint32_t i = 0; i < threadCount; i++)
    {
        int64_t nTop = nTopScanLine + i * scanLinesPerThread;
        int64_t nBottom = nTop + scanLinesPerThread;

        // the last thread takes the rest
        if (i == threadCount - 1)
            nBottom = nBottomScanLine;

        ZASSERT(nBottom <= pDestination->GetArea().bottom);
        threadRenderResults.emplace_back(renderPool.enqueue(&MultiSampleRasterizeRange, pTexture, pDestination, nTop, nBottom, fClipLeft, fClipRight, std::ref(vertexArray), isZoomedIn, nSubsamples, nAlpha));
    }

    for (const auto& result : threadRenderResults)
    {
        result.get();
    }

    mnProcessedVertices += vertexArray.size();
    return true;
}



bool ZRasterizer::Rasterize(ZBuffer* pDestination, ZBuffer* pTexture, tUVVertexArray& vertexArray, const ZRect* pClip)
{
    ZRect rDest = pDestination->GetArea();
    int64_t nDestStride = pDestination->GetArea().Width();
    double fTextureW = (double) pTexture->GetArea().Width() - 0.5;
    double fTextureH = (double) pTexture->GetArea().Height() - 0.5;
    uint32_t* pSourcePixels = pTexture->GetPixels();
    int64_t nTextureStride = pTexture->GetArea().Width();
    double fClipLeft;
    double fClipRight;
    int64_t nTopScanLine;
    int64_t nBottomScanLine;

    SetupRasterization(pDestination, vertexArray, rDest, pClip, fClipLeft, fClipRight, nTopScanLine, nBottomScanLine);

    for (int64_t nScanLine = nTopScanLine; nScanLine < nBottomScanLine; nScanLine++)
    {
        ZUVVertex scanLineMin;
        ZUVVertex scanLineMax;

        double fScanLineLength;

        double fTextureU;
        double fTextureV;
        double fTextureDU;
        double fTextureDV;

        SetupScanline((double) nScanLine, fClipLeft, fClipRight, scanLineMin, scanLineMax, vertexArray, fScanLineLength, fTextureU, fTextureV, fTextureDU, fTextureDV);

        int64_t nStartX = (int64_t) scanLineMin.x;
        int64_t nScanLinePixels = (int64_t) scanLineMax.x - (int64_t) scanLineMin.x;
        uint32_t* pDestPixels = pDestination->GetPixels() + nScanLine*nDestStride + nStartX;

        ZASSERT(nStartX + nScanLinePixels <= rDest.right);

        for (int64_t nCount = 0; nCount < nScanLinePixels; nCount++)
        {
            int64_t nTextureX = (int64_t) (fTextureU * fTextureW);
            int64_t nTextureY = (int64_t) (fTextureV * fTextureH);
            uint32_t nSourceCol = *(pSourcePixels + nTextureY*nTextureStride + nTextureX);
            *pDestPixels = (*pDestPixels&0xff000000)|(nSourceCol&0x00ffffff);
            pDestPixels++;

            fTextureU += fTextureDU;
            fTextureV += fTextureDV;
        }

        mnDrawnPixels += nScanLinePixels;
    }

    mnProcessedVertices += vertexArray.size();
    return true;
}

bool ZRasterizer::Rasterize(ZBuffer* pDestination, tColorVertexArray& vertexArray, const ZRect* pClip)
{
    ZRect rDest = pDestination->GetArea();
    int64_t nDestStride = pDestination->GetArea().Width();
    double fClipLeft;
    double fClipRight;
    int64_t nTopScanLine;
    int64_t nBottomScanLine;

    SetupRasterization(pDestination, vertexArray, rDest, pClip, fClipLeft, fClipRight, nTopScanLine, nBottomScanLine);

    for (int64_t nScanLine = nTopScanLine; nScanLine < nBottomScanLine; nScanLine++)
    {
        ZColorVertex scanLineMin;
        ZColorVertex scanLineMax;

        double fScanLineLength;
        double fA, fR, fG, fB;
        double fDA, fDR, fDG, fDB;

        SetupScanline((double)nScanLine, fClipLeft, fClipRight, scanLineMin, scanLineMax, vertexArray, fScanLineLength, fA, fR, fG, fB, fDA, fDR, fDG, fDB);

        int64_t nStartX = (int64_t)scanLineMin.x;
        int64_t nScanLinePixels = (int64_t)scanLineMax.x - (int64_t)scanLineMin.x;
        uint32_t* pDestPixels = pDestination->GetPixels() + nScanLine * nDestStride + nStartX;

        ZASSERT(nStartX + nScanLinePixels <= rDest.right);

        for (int64_t nCount = 0; nCount < nScanLinePixels; nCount++)
        {
            *pDestPixels = ARGB((uint32_t) fA, (uint32_t) fR, (uint32_t) fG, (uint32_t) fB);
            pDestPixels++;

            fA += fDA;
            fR += fDR;
            fG += fDG;
            fB += fDB;
        }

        mnDrawnPixels += nScanLinePixels;
    }

    mnProcessedVertices += vertexArray.size();
    return true;
}

bool ZRasterizer::RasterizeSimple(ZBuffer* pDestination, ZBuffer* pTexture, ZRect rDest, ZRect rSrc, const ZRect* pClip)
{
    tUVVertexArray verts;
    gRasterizer.RectToVerts(rDest, verts);

    double w = (double)pTexture->GetArea().Width();
    double h = (double)pTexture->GetArea().Height();

    verts[0].u = (double)rSrc.left / w;
    verts[0].v = (double)rSrc.top / h;

    verts[1].u = (double)rSrc.right / w;
    verts[1].v = (double)rSrc.top /h;

    verts[2].u = (double)rSrc.right / w;
    verts[2].v = (double)rSrc.bottom / h;

    verts[3].u = (double)rSrc.left / w;
    verts[3].v = (double)rSrc.bottom / h;

    return gRasterizer.Rasterize(pDestination, pTexture, verts, pClip);
}

bool ZRasterizer::RasterizeWithAlphaSimple(ZBuffer* pDestination, ZBuffer* pTexture, ZRect rDest, ZRect rSrc, const ZRect* pClip, uint8_t nAlpha)
{
    tUVVertexArray verts;
    gRasterizer.RectToVerts(rDest, verts);

    double w = (double)pTexture->GetArea().Width();
    double h = (double)pTexture->GetArea().Height();

    verts[0].u = (double)rSrc.left / w;
    verts[0].v = (double)rSrc.top / h;

    verts[1].u = (double)rSrc.right / w;
    verts[1].v = (double)rSrc.top / h;

    verts[2].u = (double)rSrc.right / w;
    verts[2].v = (double)rSrc.bottom / h;

    verts[3].u = (double)rSrc.left / w;
    verts[3].v = (double)rSrc.bottom / h;

    return gRasterizer.RasterizeWithAlpha(pDestination, pTexture, verts, pClip, nAlpha);
}



ZRect ZRasterizer::GetBoundingRect(tUVVertexArray& vertexArray)
{
    ZRect rBounds(MAXINT64, MAXINT64, MININT64, MININT64);
    for (uint32_t nIndex = 0; nIndex < vertexArray.size(); nIndex++)
    {
        int64_t nVertX = (int64_t) vertexArray[nIndex].x;
        int64_t nVertY = (int64_t) vertexArray[nIndex].y;
        if (rBounds.left > nVertX)
            rBounds.left = nVertX;
        if (rBounds.right < nVertX)
            rBounds.right = nVertX;
        if (rBounds.top > nVertY)
            rBounds.top = nVertY;
        if (rBounds.bottom < nVertY)
            rBounds.bottom = nVertY;
    }

    return rBounds;
}

void ZRasterizer::RectToVerts(const ZRect& r, tUVVertexArray& vertexArray)
{
    vertexArray.resize(4);

    vertexArray[0].x = (double) r.left;
    vertexArray[0].y = (double) r.top;
    vertexArray[0].u = 0.0;
    vertexArray[0].v = 0.0;


    vertexArray[1].x = (double) r.right;
    vertexArray[1].y = (double) r.top;
    vertexArray[1].u = 1.0;
    vertexArray[1].v = 0.0;

    vertexArray[2].x = (double) r.right;
    vertexArray[2].y = (double) r.bottom;
    vertexArray[2].u = 1.0;
    vertexArray[2].v = 1.0;

    vertexArray[3].x = (double) r.left;
    vertexArray[3].y = (double) r.bottom;
    vertexArray[3].u = 0.0;
    vertexArray[3].v = 1.0;
}
void ZRasterizer::RectToVerts(const ZRect& r, tColorVertexArray& vertexArray)
{
    vertexArray.resize(4);

    vertexArray[0].x = (double)r.left;
    vertexArray[0].y = (double)r.top;

    vertexArray[1].x = (double)r.right;
    vertexArray[1].y = (double)r.top;

    vertexArray[2].x = (double)r.right;
    vertexArray[2].y = (double)r.bottom;

    vertexArray[3].x = (double)r.left;
    vertexArray[3].y = (double)r.bottom;
}

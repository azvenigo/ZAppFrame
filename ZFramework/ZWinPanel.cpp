#include "ZWinPanel.h"
#include "ZWinSlider.h"
#include "ZWinImage.h"
#include "ZWinText.h"
#include "ZWinBtn.h"
#include "ZStringHelpers.h"
#include "ZMessageSystem.h"
#include "tinyxml2.h"
#include "ZGraphicSystem.h"
#include "ZScreenBuffer.h"
#include "zhelpers/StringHelpers.h"
#include "Resources.h"
#include <map>
#include <utility>
#include <vector>
#include <functional>
#include <cmath>

using namespace std;


namespace
{
    const char* kCloseTabName = "panel_close_tab";

    // Panel descriptions have always used URL encoding for serialized styles, messages and submenus.
    string PanelAttribute(const tinyxml2::XMLElement* element, const char* name)
    {
        const char* value = element->Attribute(name);
        return value ? SH::URL_Decode(value) : string();
    }

    void AppendPanelAttribute(string& xml, const char* name, const string& value)
    {
        xml += " ";
        xml += name;
        xml += "=\"" + SH::URL_Encode(value) + "\"";
    }

    // The close tab (close_tab in a layout): an ear of the same well the razor finish sinks a menu's column
    // of keys into, standing on the top of it toward the right, with an X in it that lights up under the
    // pointer.
    class ZWinCloseTab : public ZWinBtn
    {
    public:
        ZWinCloseTab() : mbHover(false) {}

        virtual bool OnMouseIn()
        {
            mbHover = true;
            Invalidate();
            return ZWinBtn::OnMouseIn();
        }

        virtual bool OnMouseOut()
        {
            mbHover = false;
            Invalidate();
            return ZWinBtn::OnMouseOut();
        }

    protected:
        virtual bool Paint()
        {
            if (!mpParentWin || !mpParentWin->mbVisible)
                return false;
            if (!PrePaintCheck())
                return false;

            const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

            // Rounded at the top, so what the panel shows there shows around it.
            if (!PaintFromParent())
                return true;

            const ZRect rTab(mAreaLocal);
            const int64_t h = rTab.Height();
            ZGUI::PaintSurface(mpSurface.get(), rTab, ZGUI::kSurfaceWell, std::min<int64_t>(h / 2, ZGUI::CardRadius()), ZBuffer::kCornerTL | ZBuffer::kCornerTR);

            // Two strokes crossing in the middle, each worked out in its own frame: along it and across it.
            // Nudged down and right while pressed, as a key's caption is.
            const double kRoot2 = 1.41421356;
            const double fHalfLen = h * 0.2 * kRoot2;               // half a stroke's length: corner to corner of a square 40% of the tab's height
            const double fHalfW = std::max(0.7, h * 0.055);         // half its thickness
            const int64_t nPress = (mDrawState == kDown) ? 1 : 0;
            const double cx = rTab.Width() / 2.0 + nPress;
            const double cy = h / 2.0 + nPress;

            mpSurface->FillShape(rTab, gAppPalette.Get(mbHover ? ZGUI::kRoleText : ZGUI::kRoleTextSubtle), [=](double x, double y)
            {
                const double a = (x - cx + y - cy) / kRoot2;        // along the stroke from the top left
                const double b = (x - cx - (y - cy)) / kRoot2;      // along the one from the bottom left
                return (fabs(a) <= fHalfLen && fabs(b) <= fHalfW) || (fabs(b) <= fHalfLen && fabs(a) <= fHalfW);
            });

            return ZWin::Paint();
        }

        std::atomic<bool> mbHover;
    };
}



// A panel's layout is rows of controls, each with its attributes:
//
// <panel attribs>
//     <row> <control attribs/> </row>
// </panel>




ZWinPanel::ZWinPanel() : mBehavior(kNone)
{
    mRows = 0;
    mIdleSleepMS = 250;

    if (msWinName.empty())
        msWinName = "ZWinPanel_" + gMessageSystem.GenerateUniqueTargetName();

    mbAcceptsCursorMessages = true;
    mbMouseWasOver = false;
    mDrawBorder = false;
    mbGroupFrames = true;
    mfIconInset = 0.0f;
    mbUniformCaptions = false;
    mbTransparent = false;
    mbGroundFromParent = false;
    mbFillRows = false;
    mnCloseTabH = 0;
    mbConditionalVisible = false;
    mbSetVisibility = false;
    mSpacers = 0;
    mnCaptionFitSignature = 0;
    mnVisibilitySignature = 0;
}

ZWinPanel::~ZWinPanel()
{
}


bool ZWinPanel::Init()
{
    if (mbInitted)
        return true;

    if (!ParseLayout())
        return false;

    UpdateUI();
    return ZWin::Init();
}

bool ZWinPanel::Shutdown()
{
    return ZWin::Shutdown();
};

bool ZWinPanel::SetElementAspect(const string& sWinName, float aspect, float minaspect)
{
    if (aspect <= 0.0f)
        return false;

    {
        const std::lock_guard<std::recursive_mutex> layoutLock(mLayoutMutex);

        RowElement* pFound = nullptr;
        for (auto& r : mRegistered)
        {
            if (r.winname == sWinName)
            {
                pFound = &r;
                break;
            }
        }

        if (!pFound)
            return false;

        if (pFound->aspectratio == aspect && pFound->minaspect == minaspect)
            return true;        // nothing moved; don't force a relayout

        pFound->aspectratio = aspect;
        pFound->minaspect = minaspect;
    }

    // The row has to be refitted around the new width, and the captions to the boxes that come out of it.
    // Outside the lock: UpdateUI takes it itself, recursively.
    UpdateUI();
    Invalidate();
    return true;
}

bool ZWinPanel::Paint()
{
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface->GetMutex());
   
    // The drawn finishes' ground brings its own hairline edge, so it stands in for the fill and the border
    // both.
    const bool bDrawn = ZGUI::DrawnFinish();
    const bool bStudio = (ZGUI::gFinish == ZGUI::kFinishStudio);

    // Over a picture its parent draws, the ground is that picture as it is now. Not ready yet (the parent
    // is mid-repaint): nothing this time, as its repaint invalidates us again when it's done.
    if (mbGroundFromParent)
    {
        if (!PaintFromParent())
            return true;
    }
    // A transparent panel's ground is what was under it when it opened. A backdrop of the wrong size
    // (resized while open) falls back to the ordinary ground and doesn't show garbage.
    else if (mbTransparent && mpBackdrop && mpBackdrop->GetArea().Width() == mAreaLocal.Width() && mpBackdrop->GetArea().Height() == mAreaLocal.Height())
    {
        mpSurface->Blt(mpBackdrop.get(), mpBackdrop->GetArea(), mAreaLocal);
    }
    else
    {
        if (ARGB_A(mStyle.bgCol) > 0x0f)
        {
            if (bDrawn)
                ZGUI::PaintSurface(mpSurface.get(), mAreaLocal, ZGUI::kSurfaceFrame);
            else
                mpSurface->Fill(mStyle.bgCol);
        }
        if (mDrawBorder && !bDrawn)
        {
            ZRect rBounds(mAreaLocal);
            mpSurface->DrawRectAlpha(0x88000000, rBounds);
            rBounds.Offset(1, 1);
            mpSurface->DrawRectAlpha(0x88ffffff, rBounds);
        }
    }


    tGroupNameToWinList groups = GetChildGroups();

    // Every group of keys gets a tray: one capsule well sunk into the bar with the group's keys butted
    // together inside it, rounded only at the two ends of the run. The gap between trays is what separates
    // the groups.
    //
    // Studio's tray is a panel instead, raised off the frame and rounded concentric with its keys' small
    // corners (ZWinBtn::FaceRadius).
    std::unordered_set<string> trayGroups;
    if (bDrawn && !mbGroupFrames)
    {
        for (auto& group : groups)
        {
            ZRect rTray;
            bool bVertical = false;
            if (!TrayBounds(group.first, group.second, rTray, &bVertical))
                continue;

            if (bVertical)
            {
                // A column: inset at the sides instead, and rounded to sit concentric with its end keys,
                // which take the card radius (ZWinBtn::FaceRadius).
                int64_t nKeyH = rTray.Height();
                for (ZWin* pWin : group.second)
                {
                    if (pWin->mbVisible)
                        nKeyH = std::min(nKeyH, pWin->mAreaInParent.Height());
                }

                rTray.Deflate(ZWinBtn::TrayInsetV(nKeyH), 0);
                const int64_t nRadius = bStudio ? ZGUI::StudioKeyRadius(nKeyH) + ZWinBtn::TrayLip(nKeyH) : std::min(nKeyH / 2, ZGUI::CardRadius() + ZWinBtn::TrayLip(nKeyH));
                ZGUI::PaintSurface(mpSurface.get(), rTray, ZGUI::kSurfaceTray, nRadius);
            }
            else
            {
                const int64_t nKeyH = rTray.Height();
                rTray.Deflate(0, ZWinBtn::TrayInsetV(nKeyH));
                const int64_t nRadius = bStudio ? ZGUI::StudioKeyRadius(nKeyH - ZWinBtn::TrayFaceInsetV(nKeyH) * 2) + ZWinBtn::TrayLip(nKeyH) : rTray.Height() / 2;
                ZGUI::PaintSurface(mpSurface.get(), rTray, ZGUI::kSurfaceTray, nRadius);
            }
            trayGroups.insert(group.first);
        }
    }

    // Without frames the only thing separating two groups is the gap between them. The razor finish
    // engraves a divider down the middle of that gap: a dark line with a catch-light beside it. Studio
    // rules a single hairline in the panels' edge color.
    if (bDrawn && !mbGroupFrames)
    {
        vector<ZWin*> grouped;
        for (auto& group : groups)
        {
            for (ZWin* pWin : group.second)
            {
                if (pWin->mbVisible)
                    grouped.push_back(pWin);
            }
        }

        std::sort(grouped.begin(), grouped.end(), [](ZWin* a, ZWin* b)
        {
            const ZRect& ra = a->mAreaInParent;
            const ZRect& rb = b->mAreaInParent;
            return (ra.top != rb.top) ? ra.top < rb.top : ra.left < rb.left;
        });

        for (size_t i = 1; i < grouped.size(); i++)
        {
            const ZRect& rPrev = grouped[i - 1]->mAreaInParent;
            const ZRect& rNext = grouped[i]->mAreaInParent;
            const int64_t nGap = rNext.left - rPrev.right;

            // Same row, different group, and a real gap: not the open stretch between the left-aligned run
            // and the right-aligned one, where a line would divide nothing.
            if (rPrev.top != rNext.top || grouped[i - 1]->msWinGroup == grouped[i]->msWinGroup || nGap <= 0 || nGap > rPrev.Height())
                continue;

            // A tray is its own edge; a line beside it would be a second one.
            if (trayGroups.count(grouped[i - 1]->msWinGroup) || trayGroups.count(grouped[i]->msWinGroup))
                continue;

            const int64_t nX = rPrev.right + nGap / 2;
            const int64_t nTrim = rPrev.Height() / 5;

            ZRect rLine(nX - 1, rPrev.top + nTrim, nX, rPrev.bottom - nTrim);
            const bool bDark = ZGUI::IsDarkCol(gAppPalette.Get(ZGUI::kRoleBase));
            if (bStudio)
            {
                mpSurface->FillAlpha(bDark ? 0x1fffffff : 0x30000000, &rLine);
                continue;
            }

            // Weighted for the ground: on a light one the shade is the faint half and the catch-light the
            // strong one.
            mpSurface->FillAlpha(bDark ? 0x8c000000 : 0x38000000, &rLine);
            rLine.Offset(1, 0);
            mpSurface->FillAlpha(bDark ? 0x1affffff : 0xa6ffffff, &rLine);
        }
    }

    for (auto& group : groups)
    {
        if (!mbGroupFrames)
            break;

        ZRect rBounds(GetBounds(group.second));
        ZRect rCaption(rBounds);

        rBounds.Inflate(gDefaultGroupingStyle.pad.h, gDefaultGroupingStyle.pad.v);
        rBounds.right--;
        rBounds.bottom--;

        mpSurface->DrawRectAlpha(0x88000000, rBounds);
        rBounds.Offset(1, 1);
        mpSurface->DrawRectAlpha(0x88ffffff, rBounds);



        rCaption.Offset(gDefaultGroupingStyle.pad.h, -gDefaultGroupingStyle.fp.Height());
        gDefaultGroupingStyle.Font()->DrawTextParagraph(mpSurface.get(), group.first, rCaption);
    }

    return ZWin::Paint();
}


bool ZWinPanel::Process()
{
    if (IsSet(kHideOnMouseExit))
    {
        if (gInput.captureWin == nullptr)   // only process this if no window has capture
        {
            if (mbMouseWasOver && mbVisible)
            {
                if (!mAreaAbsolute.PtInRect(gInput.lastMouseMove))
                {
                    mbMouseWasOver = false;
                    mbConditionalVisible = false;
                    SetVisible(false);
                }
            }

            if (mAreaAbsolute.PtInRect(gInput.lastMouseMove))
            {
                mbMouseWasOver = true;
            }

            if (mbConditionalVisible != mbVisible)
                UpdateVisibility();
        }
    }

    if (IsSet(kShowOnTrigger))
    {
        if (gInput.captureWin == nullptr)
        {
            const bool bSuppressed = mnTriggerSuppressKey && gInput.IsKeyDown(mnTriggerSuppressKey);
            mbConditionalVisible = !bSuppressed && (mrTrigger.PtInRect(gInput.lastMouseMove) || mAreaAbsolute.PtInRect(gInput.lastMouseMove));
            if (mbConditionalVisible != mbVisible)
                UpdateVisibility();
        }
    }

    // A row only reserves room for children that are showing, so one the app shows or hides by message
    // needs a fresh layout. The ones UpdateUI hid itself are left out: hiding them must not trigger another
    // layout.
    if (mbVisible)
    {
        // mRegistered and mDropped, same as FitCaptions. The child pointers themselves outlive the scan,
        // since a panel's children are only destroyed with the panel (see mPanelLayout).
        const std::lock_guard<std::recursive_mutex> layoutLock(mLayoutMutex);
        size_t nVis = 0;
        for (auto& r : mRegistered)
        {
            if (r.winname.empty() || mDropped.count(r.winname))
                continue;
            ZWin* pWin = GetChildWindowByWinName(r.winname);
            nVis = nVis * 31 + ((pWin && pWin->mbVisible) ? 2 : 1);
        }
        if (nVis != mnVisibilitySignature)
        {
            mnVisibilitySignature = nVis;
            UpdateUI();
            Invalidate();       // the group dividers are drawn here, between wherever the children now are
        }
    }

    // Captions are pushed in by message, after layout, so this is where one that changed since the last
    // pass gets its size decided. Free when nothing changed: see the signature check.
    FitCaptions();

    return ZWin::Process();
}

void ZWinPanel::UpdateVisibility()
{
    bool bShouldBeVisible = mbConditionalVisible || mbSetVisibility;
    if (bShouldBeVisible != mbVisible)
    {
        if (mpParentWin)
            mpParentWin->InvalidateChildren();
        if (bShouldBeVisible)
        {
            UpdateUI();
            CaptureBackdrop();      // placed, and not yet in the visibility list
            mIdleSleepMS = 25;
        }
        else
        {
            if (IsSet(kShowOnTrigger))
                mIdleSleepMS = 200;
            else
                mIdleSleepMS = 30000;
        }

    }

    ZWin::SetVisible(bShouldBeVisible);
}

// The compositor treats every window as an opaque rect, so a panel can't let what is under it show through.
// A transparent one takes a copy of it instead, as it opens. It goes stale if that changes while the panel
// is open, which is fine for a menu.
void ZWinPanel::CaptureBackdrop()
{
    if (!mbTransparent || !mpSurface || mAreaAbsolute.Width() <= 0 || mAreaAbsolute.Height() <= 0)
        return;

    tZBufferPtr pBackdrop(new ZBuffer());
    pBackdrop->Init(mAreaAbsolute.Width(), mAreaAbsolute.Height());
    gpGraphicSystem->GetScreenBuffer()->CopyVisibleRects(pBackdrop.get(), mAreaAbsolute);

    const std::lock_guard<std::recursive_mutex> lock(mpSurface->GetMutex());
    mpBackdrop = pBackdrop;
}


bool ZWinPanel::ParseLayout()
{
    tinyxml2::XMLDocument tree;
    if (tree.Parse(mPanelLayout.c_str()) != tinyxml2::XML_SUCCESS)
    {
        ZERROR("Invalid panel XML: ", tree.ErrorStr());
        return false;
    }

    const tinyxml2::XMLElement* pPanel = tree.FirstChildElement("panel");
    if (!pPanel)
        return false;

    // Panel attributes
    if (SH::ToBool(PanelAttribute(pPanel, "show_on_mouse_enter")))
        mBehavior |= kShowOnTrigger;


    if (SH::ToBool(PanelAttribute(pPanel, "hide_on_mouse_exit")))
        mBehavior |= kHideOnMouseExit;

    if (SH::ToBool(PanelAttribute(pPanel, "hide_on_button")))
        mBehavior |= kHideOnButton;
    else if (SH::ToBool(PanelAttribute(pPanel, "close_on_button")))
        mBehavior |= kCloseOnButton;

    if (pPanel->Attribute("spacers"))
        mSpacers = (int32_t)SH::ToInt(PanelAttribute(pPanel, "spacers"));
    mDrawBorder = SH::ToBool(PanelAttribute(pPanel, "border"));

    if (pPanel->Attribute("groupframes"))
        mbGroupFrames = SH::ToBool(PanelAttribute(pPanel, "groupframes"));
    if (pPanel->Attribute("icon_inset"))
        mfIconInset = (float)SH::ToDouble(PanelAttribute(pPanel, "icon_inset"));
    mbUniformCaptions = SH::ToBool(PanelAttribute(pPanel, "uniform_captions"));
    mbTransparent = SH::ToBool(PanelAttribute(pPanel, "transparent"));
    mbGroundFromParent = SH::ToBool(PanelAttribute(pPanel, "ground_from_parent"));
    mbFillRows = SH::ToBool(PanelAttribute(pPanel, "fill_rows"));
    if (pPanel->Attribute("close_tab"))
        mnCloseTabH = std::max<int64_t>(0, SH::ToInt(PanelAttribute(pPanel, "close_tab")));
    msCloseTabMessage = PanelAttribute(pPanel, "close_msg");

    // Through SetStyle, not straight at mStyle: a layout that names a style is its owner speaking, so
    // ComputeLooks below must not put gDefaultPanelStyle back over it on a theme change. Applying the
    // authored value again afterwards is then the owner's job (see ZWin.h).
    if (pPanel->Attribute("style"))
        SetStyle(ZGUI::Style(PanelAttribute(pPanel, "style")));

    if (pPanel->Attribute("rel_area_desc"))
    {
        ZGUI::RA_Descriptor rad(PanelAttribute(pPanel, "rel_area_desc"));
        mBehavior |= kRelativeArea;
        SetRelativeArea(rad);
    }

    for (auto pRow = pPanel->FirstChildElement("row"); pRow; pRow = pRow->NextSiblingElement("row"))
    {
        if (!ParseRow(pRow))
            return false;
        mRows++;
    }

    // Not one of the rows' elements: UpdateUI places it itself, above them.
    if (mnCloseTabH > 0)
    {
        ZWinCloseTab* pTab = new ZWinCloseTab();
        pTab->msWinName = kCloseTabName;
        pTab->SetTooltip("Close");
        pTab->msButtonMessage = msCloseTabMessage + "{kill_child;name=" + msWinName + "}";
        ChildAdd(pTab);
    }

    return true;
}

bool ZWinPanel::Registered(const std::string& _name)
{
    for (auto& r : mRegistered)
    {
        if (r.winname == _name)
            return true;
    }

    return false;
}

tRowElements ZWinPanel::GetRowElements(int32_t row, ZGUI::ePosition alignment)
{
    tRowElements wins;
    if (row >= 0 && row < mRows)
    {
        for (auto& r : mRegistered)
        {
            if (r.row == row)
            {
                if ((alignment & ZGUI::R) && ((r.style.pos & ZGUI::R) == 0))  // if asking for right alignment but element alignment isn't right aligned skip
                    continue;
                wins.push_back(r);
            }
        }
    }

    return wins;
}

string ZWinPanel::MakeButton(const string& id, const string& group, const string& caption, const string& svgpath, const string& tooltip, const string& message, float aspect, ZGUI::Style btnstyle, ZGUI::Style captionstyle, int32_t drop, float minaspect)
{
    string s = "<button";
    AppendPanelAttribute(s, "id", id);
    if (!group.empty())
        AppendPanelAttribute(s, "group", group);
    if (!caption.empty())
        AppendPanelAttribute(s, "caption", caption);
    if (!svgpath.empty())
        AppendPanelAttribute(s, "svgpath", svgpath);
    if (aspect != 1.0)
        AppendPanelAttribute(s, "aspect", SH::FromDouble(aspect));
    if (drop > 0)
        AppendPanelAttribute(s, "drop", SH::FromInt(drop));
    if (minaspect > 0.0f)
        AppendPanelAttribute(s, "minaspect", SH::FromDouble(minaspect));
    if (!tooltip.empty())
        AppendPanelAttribute(s, "tooltip", tooltip);
    if (!message.empty())
        AppendPanelAttribute(s, "msg", message);
    if (!btnstyle.Uninitialized())
        AppendPanelAttribute(s, "style", (string)btnstyle);
    if (!captionstyle.Uninitialized())
        AppendPanelAttribute(s, "captionstyle", (string)captionstyle);

    s += "/>";

    return s;
}

string ZWinPanel::MakeSubmenu(const string& id, const string& group, const string& caption, const string& svgpath, const string& tooltip, const string& panellayout, ZGUI::RA_Descriptor rad, float aspect, ZGUI::Style style, ZGUI::Style captionstyle, float minaspect)
{
    string s = "<panelbutton";
    AppendPanelAttribute(s, "id", id);
    if (!group.empty())
        AppendPanelAttribute(s, "group", group);
    if (!caption.empty())
        AppendPanelAttribute(s, "caption", caption);
    if (!svgpath.empty())
        AppendPanelAttribute(s, "svgpath", svgpath);
    if (aspect != 1.0)
        AppendPanelAttribute(s, "aspect", SH::FromDouble(aspect));
    if (minaspect > 0.0f)
        AppendPanelAttribute(s, "minaspect", SH::FromDouble(minaspect));
    if (!captionstyle.Uninitialized())
        AppendPanelAttribute(s, "captionstyle", (string)captionstyle);
    if (!tooltip.empty())
        AppendPanelAttribute(s, "tooltip", tooltip);
    assert(!panellayout.empty());
    AppendPanelAttribute(s, "layout", panellayout);
    AppendPanelAttribute(s, "rad", (string)rad);
    if (!style.Uninitialized())
        AppendPanelAttribute(s, "style", (string)style);
    s += "/>";

    return s;
}

string ZWinPanel::MakeRadio(const string& id, const string& group, const string& radiogroup, const string& caption, const string& svgpath, const string& tooltip, const string& checkmessage, const string& uncheckmessage, float aspect, ZGUI::Style checkedStyle, ZGUI::Style uncheckedStyle, int32_t drop, float minaspect, bool indicator)
{
    string s = "<radio";
    AppendPanelAttribute(s, "id", id);
    if (!group.empty())
        AppendPanelAttribute(s, "group", group);
    if (!radiogroup.empty())
        AppendPanelAttribute(s, "radiogroup", radiogroup);
    if (!caption.empty())
        AppendPanelAttribute(s, "caption", caption);
    if (!svgpath.empty())
        AppendPanelAttribute(s, "svgpath", svgpath);
    if (aspect != 1.0)
        AppendPanelAttribute(s, "aspect", SH::FromDouble(aspect));
    if (drop > 0)
        AppendPanelAttribute(s, "drop", SH::FromInt(drop));
    if (minaspect > 0.0f)
        AppendPanelAttribute(s, "minaspect", SH::FromDouble(minaspect));
    if (indicator)
        AppendPanelAttribute(s, "indicator", "1");
    if (!tooltip.empty())
        AppendPanelAttribute(s, "tooltip", tooltip);
    if (!checkmessage.empty())
        AppendPanelAttribute(s, "checkmsg", checkmessage);
    if (!uncheckmessage.empty())
        AppendPanelAttribute(s, "uncheckmsg", uncheckmessage);
    if (!checkedStyle.Uninitialized())
        AppendPanelAttribute(s, "checkedstyle", (string)checkedStyle);
    if (!uncheckedStyle.Uninitialized())
        AppendPanelAttribute(s, "uncheckedstyle", (string)uncheckedStyle);

    s += "/>";

    return s;
}



bool ZWinPanel::ParseRow(const tinyxml2::XMLElement* pRow)
{
    ZASSERT(pRow);
    for (auto control = pRow->FirstChildElement(); control; control = control->NextSiblingElement())
    {

        string type = control->Name();
        string id = PanelAttribute(control, "id");
        string groupname = PanelAttribute(control, "group");


        RowElement reg(id, groupname, mRows);
        if (control->Attribute("aspect"))
            reg.aspectratio = (float)SH::ToDouble(PanelAttribute(control, "aspect"));
        if (control->Attribute("minaspect"))
            reg.minaspect = (float)SH::ToDouble(PanelAttribute(control, "minaspect"));
        if (control->Attribute("drop"))
            reg.drop = (int32_t)SH::ToInt(PanelAttribute(control, "drop"));
        if (control->Attribute("style"))
            reg.style = ZGUI::Style(PanelAttribute(control, "style"));


        string msgSuffix;
        if (IsSet(kHideOnButton))
        {
            msgSuffix = "{set_visible;visible=0;target=" + GetTargetName() + "}";
        }
        else if (IsSet(kCloseOnButton))
        {
            msgSuffix = "{kill_child;name=" + msWinName + "}";
        }

        ZWin* pWin = nullptr;

        if (type == "panelbutton")
        {
            pWin = new ZWinPopupPanelBtn();
            ZWinPopupPanelBtn* pBtn = (ZWinPopupPanelBtn*)pWin;
            pBtn->mPanelLayout = PanelAttribute(control, "layout");
            pBtn->mSVGImage.imageFilename = ResolveTokens(PanelAttribute(control, "svgpath"));
            if (control->Attribute("caption"))
            {
                pBtn->mCaption.sText = PanelAttribute(control, "caption");

                if (control->Attribute("captionstyle"))
                    pBtn->SetCaptionStyle(ZGUI::Style(PanelAttribute(control, "captionstyle")));
            }
            if (control->Attribute("rad"))
                pBtn->panelRAD = PanelAttribute(control, "rad");
        }
        else if (type == "button")
        {
            pWin = new ZWinBtn();
            ZWinBtn* pBtn = (ZWinBtn*)pWin;

            if (control->Attribute("caption"))
            {
                pBtn->mCaption.sText = PanelAttribute(control, "caption");

                if (control->Attribute("captionstyle"))
                    pBtn->SetCaptionStyle(ZGUI::Style(PanelAttribute(control, "captionstyle")));
            }
            if (control->Attribute("svgpath"))
            {
                pBtn->mSVGImage.imageFilename = ResolveTokens(PanelAttribute(control, "svgpath"));
            }

            pBtn->msButtonMessage = PanelAttribute(control, "msg") + msgSuffix;
        }
        else if (type == "radio")
        {
            pWin = new ZWinCheck();
            ZWinCheck* pCheck = (ZWinCheck*)pWin;
            pCheck->msButtonMessage = PanelAttribute(control, "checkmsg") + msgSuffix;
            pCheck->msUncheckMessage = PanelAttribute(control, "uncheckmsg") + msgSuffix;
            pCheck->msRadioGroup = PanelAttribute(control, "radiogroup") + msgSuffix;

            if (control->Attribute("checkedstyle"))
                pCheck->SetCheckedStyle(ZGUI::Style(PanelAttribute(control, "checkedstyle")));
            if (control->Attribute("uncheckedstyle"))
                pCheck->SetUncheckedStyle(ZGUI::Style(PanelAttribute(control, "uncheckedstyle")));
            pCheck->mbIndicator = SH::ToInt(PanelAttribute(control, "indicator")) != 0;

            if (control->Attribute("svgpath"))
                pCheck->mSVGImage.imageFilename = ResolveTokens(PanelAttribute(control, "svgpath"));

        }
        else if (type == "label")
        {
            pWin = new ZWinLabel();
            ZWinLabel* pLabel = (ZWinLabel*)pWin;
            pLabel->msText = PanelAttribute(control, "caption");
            pLabel->OwnStyle().pos = ZGUI::Fit;
        }
        else if (type == "space")
        {
        }
        else
        {
            ZASSERT(false);
            ZERROR("Unsupported type:", type);
            return false;
        }

        reg.isbutton = (type == "button" || type == "panelbutton" || type == "radio");

        // Common attributes for windows
        if (pWin)
        {
            if (id.empty() || Registered(id))
            {
                ZERROR("ID:", id, " invalid. Must have unique IDs for each registered element.");
                assert(false);
                return false;
            }


            pWin->msWinGroup = reg.groupname;
            pWin->SetTooltip(PanelAttribute(control, "tooltip"));
            pWin->msWinName = id;
            ChildAdd(pWin);

            // if any windows are part of draw groups, enable the flag
            if (!pWin->msWinGroup.empty() && mbGroupFrames)
            {
                mBehavior |= kDrawGroupFrames;
            }
        }


        mRegistered.emplace_back(std::move(reg));
    }

    return true;
}

bool ZWinPanel::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();
    if (sType == "closepanel")
    {
        if (mpParentWin)
            mpParentWin->SetFocus();
        gMessageSystem.Post(ZMessage("kill_child", "name", msWinName));
        return true;
    }

    return ZWin::HandleMessage(message);
}

void ZWinPanel::UpdateUI()
{
    const std::lock_guard<std::recursive_mutex> layoutLock(mLayoutMutex);

    ZRect ref = mAreaLocal;
    ZGUI::Style style = mStyle;

    if (mBehavior&kRelativeArea)
    {
        assert(!mRAD.referenceWindow.empty());

        if (mRAD.referenceWindow == "full")
            ref = grFullArea;
        else
        {
            ZWin* pWin = GetTopWindow()->GetChildWindowByWinNameRecursive(mRAD.referenceWindow);
            assert(pWin);
            if (pWin)
            {
                ref = pWin->mAreaAbsolute;
            }
        }

        SetArea(ZGUI::Align(mAreaAbsolute, ref, (ZGUI::ePosition)mRAD.alignment, mStyle.pad.h, mStyle.pad.v, mRAD.wRatio, mRAD.hRatio, mRAD.minWidth, mRAD.minHeight, mRAD.maxWidth, mRAD.maxHeight));
        ref = mAreaLocal;
    }

    if (mRows > 0 && ref.Area())
    {
        ZRect controlArea = ref;
        controlArea.top += mnCloseTabH;     // the close tab's, above the rows

        int64_t spaceBetweenRows = mSpacers * mStyle.pad.v;
        int64_t totalSpaceBetweenRows = (mRows - 1) * spaceBetweenRows;

        int64_t rowh = (controlArea.Height()-totalSpaceBetweenRows)/mRows;

        for (int32_t row = 0; row < mRows; row++)
        {
            // rowh tall, not rowh plus the spacing. A row that overhung the panel would leave a black strip
            // under each key, as a button paints what is behind it from the panel.
            const int64_t nRowTop = controlArea.top + row * (rowh + spaceBetweenRows);
            ZRect rRowArea(controlArea.left, nRowTop, controlArea.right, nRowTop + rowh);

            if (IsSet(kDrawGroupFrames))
            {
                rRowArea.Deflate(gDefaultGroupingStyle.pad.h * 2, gDefaultGroupingStyle.pad.v * 2);
            }

            // Right-aligned elements are those whose style asks for R; everything else runs from the left.
            tRowElements rightElements = GetRowElements(row, ZGUI::R);
            tRowElements leftElements;
            for (auto& e : GetRowElements(row))
            {
                if ((e.style.pos & ZGUI::R) == 0)
                    leftElements.push_back(e);
            }

            size_t nTotalElements = leftElements.size() + rightElements.size();

            // Nothing to place, or no room to place it in: rRowArea.Width() <= 0 happens in a narrow window
            // after the group-frame deflate above. A negative width must never reach the arithmetic below,
            // which would hand a child SetArea() a garbage rect.
            if (nTotalElements == 0 || rRowArea.Width() <= 0 || rRowArea.Height() <= 0)
                continue;

            const int64_t h = rRowArea.Height();

            // Space between two groups. With frames drawn it has to clear the frame outlines; without them
            // it is the only thing separating the groups, so it scales with the row.
            //
            // The razor finish draws a divider in that gap (see Paint) and its keys already sit apart from
            // one another, so a group boundary needs more room there.
            //
            // Razor keys in one group butt together inside their tray, so the padding between them goes;
            // the tray's own edge then marks the group.
            //
            // Studio panels need only a gutter between them: each has its own edge.
            const int64_t nUnframedGap = (ZGUI::gFinish == ZGUI::kFinishRazor) ? h * 9 / 20 : (ZGUI::gFinish == ZGUI::kFinishStudio) ? h / 5 : h / 3;
            const int64_t nGroupGap = mbGroupFrames ? gDefaultGroupingStyle.pad.h * 4 : std::max<int64_t>(4, nUnframedGap);
            std::unordered_set<string> buttedGroups;
            for (auto& group : GetChildGroups())
            {
                if (IsTrayGroup(group.first, group.second))
                    buttedGroups.insert(group.first);
            }
            auto PadBetween = [&](const RowElement& a, const RowElement& b)
            {
                return (a.groupname == b.groupname && buttedGroups.count(a.groupname)) ? 0 : (int64_t)mStyle.pad.h;
            };

            // Fitting a row, in the order things give way:
            //  1. Every element at its authored width, h * aspect.
            //  2. Too wide: wide elements squeeze toward h * MinAspect(), all by the same fraction of
            //     their own slack, so a row of labeled buttons narrows evenly. Square icons have no
            //     slack and keep their size.
            //  3. Still too wide at every floor: hide elements that allow it, highest drop first.
            //  4. Nothing left to hide: scale everything down together, icons included.
            //
            // Hidden elements are remembered so they come back when the window widens. Elements that were
            // never hidden here are left alone, since their visibility belongs to the app.
            auto Active = [&](const tRowElements& els, const std::unordered_set<string>& hidden)
            {
                tRowElements out;
                for (auto& e : els)
                {
                    if (e.winname.empty() || hidden.count(e.winname) == 0)
                        out.push_back(e);
                }
                return out;
            };

            // The left run starts hard against the edge, so it pays only for the padding between its
            // elements, or a row holding a single button would stop short of the right edge. The right run
            // is placed with the padding outside each one.
            auto FixedCost = [&](const tRowElements& els, bool bPadAfterLast)
            {
                int64_t n = (bPadAfterLast && !els.empty()) ? mStyle.pad.h : 0;
                for (size_t i = 1; i < els.size(); i++)
                {
                    n += PadBetween(els[i - 1], els[i]);
                    if (els[i - 1].groupname != els[i].groupname)
                        n += nGroupGap;
                }
                return n;
            };

            // Only elements a caller can see take part. An app-hidden element must not reserve room it
            // isn't using.
            auto Shown = [&](const RowElement& e)
            {
                if (e.winname.empty())
                    return true;
                if (mDropped.count(e.winname))
                    return true;       // hidden by us: still a candidate for coming back
                ZWin* pWin = GetChildWindowByWinName(e.winname);
                return pWin == nullptr || pWin->mbVisible;
            };

            tRowElements leftShown, rightShown;
            for (auto& e : leftElements)  if (Shown(e)) leftShown.push_back(e);
            for (auto& e : rightElements) if (Shown(e)) rightShown.push_back(e);

            const int64_t nAvail = rRowArea.Width();

            std::unordered_set<string> hidden;
            tRowElements leftActive, rightActive;
            double fSqueeze = 0.0;      // 0 = authored widths, 1 = every element at its floor
            double fScale = 1.0;        // step 4 only

            // Collect the droppable elements once, highest drop first.
            vector<RowElement> droppable;
            for (auto& e : leftShown)  if (e.drop > 0 && !e.winname.empty()) droppable.push_back(e);
            for (auto& e : rightShown) if (e.drop > 0 && !e.winname.empty()) droppable.push_back(e);
            std::stable_sort(droppable.begin(), droppable.end(), [](const RowElement& a, const RowElement& b) { return a.drop > b.drop; });

            size_t nNextDrop = 0;
            while (true)
            {
                leftActive = Active(leftShown, hidden);
                rightActive = Active(rightShown, hidden);

                int64_t nFull = 0, nFloor = 0;
                for (auto* pList : { &leftActive, &rightActive })
                {
                    for (auto& e : *pList)
                    {
                        nFull += std::llround(h * e.aspectratio);
                        nFloor += (int64_t)(h * e.MinAspect());
                    }
                }

                const int64_t nFixed = FixedCost(leftActive, false) + FixedCost(rightActive, true) + ((!leftActive.empty() && !rightActive.empty()) ? nGroupGap : 0);
                const int64_t nRoom = nAvail - nFixed;

                if (nFull <= nRoom)
                {
                    fSqueeze = 0.0;
                    break;
                }

                if (nFloor <= nRoom && nFull > nFloor)
                {
                    fSqueeze = (double)(nFull - nRoom) / (double)(nFull - nFloor);
                    break;
                }

                if (nNextDrop < droppable.size())
                {
                    hidden.insert(droppable[nNextDrop++].winname);
                    continue;
                }

                fSqueeze = 1.0;
                fScale = (nFloor > 0 && nRoom > 0) ? std::min(1.0, (double)nRoom / (double)nFloor) : 0.0;
                break;
            }

            auto WidthOf = [&](const RowElement& e)
            {
                // Rounded, not truncated: an aspect worked out as width / height comes back a hair under
                // the width it was made from, and truncating that loses a pixel.
                const double fFull = (double)std::llround(h * e.aspectratio);
                const double fFloor = h * e.MinAspect();
                return (int64_t)((fFull - (fFull - fFloor) * fSqueeze) * fScale);
            };

            // Apply the hide set: hide what's new in it, and bring back anything hidden earlier that now
            // fits again.
            std::vector<ZWin*> toShow;
            for (auto* pList : { &leftShown, &rightShown })
            {
                for (auto& e : *pList)
                {
                    if (e.winname.empty())
                        continue;
                    ZWin* pWin = GetChildWindowByWinName(e.winname);
                    if (!pWin)
                        continue;

                    const bool bHide = hidden.count(e.winname) != 0;
                    const bool bWasHidden = mDropped.count(e.winname) != 0;
                    if (bHide && !bWasHidden)
                    {
                        mDropped.insert(e.winname);
                        pWin->SetVisible(false);
                    }
                    else if (!bHide && bWasHidden)
                    {
                        toShow.push_back(pWin);     // shown once it has been placed, below
                    }
                }
            }

            // The icon is inset from the button's face, which in the razor finish is itself inset from the
            // window; measured from the window alone, the icon would crowd the key's edge. Razor icons sit
            // a little smaller on their capsule keys, which have less face than a square key of the same
            // height.
            const int64_t nFaceInset = (ZGUI::DrawnFinish() && !mbGroupFrames) ? ZWinBtn::TrayFaceInsetV(h) : ZWinBtn::FaceInsetV(h);
            int64_t nIconInset = nFaceInset + (int64_t)((h - nFaceInset * 2) * mfIconInset);
            if (ZGUI::gFinish == ZGUI::kFinishRazor && mfIconInset > 0.0f)
                nIconInset += h / 25;
            auto Place = [&](const RowElement& element, const ZRect& r)
            {
                if (element.winname.empty() || r.Width() <= 0)
                    return;
                ZWin* pWin = GetChildWindowByWinName(element.winname);
                if (!pWin)
                    return;
                pWin->SetArea(r);

                if (element.isbutton && mfIconInset > 0.0f)
                {
                    ZWinBtn* pBtn = (ZWinBtn*)pWin;
                    if (pBtn->mSVGImage.style.pad.h != nIconInset || pBtn->mSVGImage.style.pad.v != nIconInset)
                    {
                        pBtn->OwnImageStyle().pad.h = (int32_t)nIconInset;
                        pBtn->OwnImageStyle().pad.v = (int32_t)nIconInset;
                        pBtn->Invalidate();
                    }
                }
            };

            leftElements = leftActive;
            rightElements = rightActive;

            if (!leftElements.empty())
            {
                for (int i = 0; i < leftElements.size(); i++)
                {
                    RowElement& element = leftElements[i];

                    if (i > 0)
                        rRowArea.left += PadBetween(leftElements[i - 1], element);

                    bool bAddSpaceBetweenGroups = (i > 0) && leftElements[i - 1].groupname != element.groupname;    // if group name has changed from last element to current, add gap
                    if (bAddSpaceBetweenGroups)
                        rRowArea.left += nGroupGap;

                    if (rRowArea.Width() <= 0)
                        break;      // out of room: stop here, and don't hand out negative-width rects

                    int64_t w = std::max<int64_t>(0, std::min<int64_t>(rRowArea.Width(), WidthOf(element)));
                    if (mbFillRows && leftElements.size() == 1 && rightElements.empty())
                        w = rRowArea.Width();
                    int64_t x = rRowArea.left;
                    int64_t y = rRowArea.top;

                    Place(element, ZRect(x, y, x + w, y + h));

                    rRowArea.left += w;
                }
            }


            if (!rightElements.empty())
            {
                // walk over the rows backward for any windows right aligned
                for (int i = (int)rightElements.size()-1; i >= 0; i--)
                {
                    RowElement& element = rightElements[i];

                    bool bAddSpaceBetweenGroups = (i < (int)rightElements.size()-1) && (rightElements[i + 1].groupname != element.groupname);    // if group name has changed from last element to current, add gap
                    if (bAddSpaceBetweenGroups)
                        rRowArea.right -= nGroupGap;

                    if (rRowArea.Width() <= 0)
                        break;      // out of room

                    // The padding outside each one, on its right; none between butted keys.
                    const int64_t nPadRight = (i == (int)rightElements.size() - 1) ? (int64_t)mStyle.pad.h : PadBetween(element, rightElements[i + 1]);

                    int64_t w = std::max<int64_t>(0, std::min<int64_t>(rRowArea.Width() - nPadRight, WidthOf(element)));
                    int64_t x = rRowArea.right - nPadRight - w;
                    int64_t y = rRowArea.top;

                    Place(element, ZRect(x, y, x + w, y + h));

                    rRowArea.right -= (w + nPadRight);
                }
            }

            // A key brought back is shown only once it has a place: before that it could be a window with
            // no area, and it stays dropped if there is still no room for it.
            for (ZWin* pWin : toShow)
            {
                if (pWin->mAreaLocal.Area() > 0)
                {
                    mDropped.erase(pWin->msWinName);
                    pWin->SetVisible(true);
                }
            }
        }

        // Twice as wide as it is tall, at the right of the rows, ending where the top key's corner starts
        // to round, so it stands on the straight part of the top edge. In the razor finish the key's face
        // is in from the sides by the tray, and rounded by the card radius (ZWinBtn::FaceRect, FaceRadius).
        if (mnCloseTabH > 0)
        {
            ZWin* pTab = GetChildWindowByWinName(kCloseTabName);
            if (pTab)
            {
                const bool bTray = (ZGUI::DrawnFinish() && !mbGroupFrames);
                const int64_t nKeyRadius = (ZGUI::gFinish == ZGUI::kFinishStudio) ? ZGUI::StudioKeyRadius(rowh) : std::min<int64_t>(rowh / 2, ZGUI::CardRadius());
                const int64_t nCorner = bTray ? ZWinBtn::TrayFaceInsetV(rowh) + nKeyRadius : ZGUI::CornerRadius();
                const int64_t nRight = controlArea.right - nCorner;
                pTab->SetArea(ZRect(std::max<int64_t>(controlArea.left, nRight - mnCloseTabH * 2), ref.top, nRight, controlArea.top));
            }
        }

        // Every button now knows the box it ended up with, which is what caption sizing depends on.
        FitCaptions();
        AssignSegments();
    }
}

// The run of keys a group forms, if it is drawn as one tray: a named group whose visible members
// are all buttons on one row.
bool ZWinPanel::IsTrayGroup(const string& sGroup, const tWinList& members)
{
    if (sGroup.empty() || !ZGUI::DrawnFinish() || mbGroupFrames)
        return false;

    for (ZWin* pWin : members)
    {
        if (!dynamic_cast<ZWinBtn*>(pWin))
            return false;
    }

    return true;
}

// A tray runs along a row (every key at one top) or down a column (every key at one left and one width, as
// in a menu). Anything else isn't one.
bool ZWinPanel::TrayBounds(const string& sGroup, const tWinList& members, ZRect& rTray, bool* pbVertical)
{
    rTray = ZRect();
    if (!IsTrayGroup(sGroup, members))
        return false;

    bool bRow = true;
    bool bColumn = true;
    for (ZWin* pWin : members)
    {
        if (!pWin->mbVisible)
            continue;

        const ZRect& r = pWin->mAreaInParent;
        if (rTray.Area() > 0)
        {
            bRow &= (r.top == rTray.top);
            bColumn &= (r.left == rTray.left && r.right == rTray.right);
            rTray.Union(r);
        }
        else
        {
            rTray = r;
        }
    }

    // A lone key is both. In a menu (fill_rows) it is a column of one, shaped like the rows of the menus
    // that have more, and the close tab stands on it as it does on theirs.
    if (pbVertical)
        *pbVertical = !bRow || (mbFillRows && bColumn);

    return rTray.Area() > 0 && (bRow || bColumn);
}

// Tells each button where it sits in its group's tray, so it can shape its face to it.
void ZWinPanel::AssignSegments()
{
    const bool bTrays = ZGUI::DrawnFinish() && !mbGroupFrames;

    for (auto& group : GetChildGroups())
    {
        ZRect rTray;
        bool bVertical = false;
        const bool bTray = bTrays && TrayBounds(group.first, group.second, rTray, &bVertical);

        vector<ZWinBtn*> keys;
        for (ZWin* pWin : group.second)
        {
            ZWinBtn* pBtn = dynamic_cast<ZWinBtn*>(pWin);
            if (!pBtn)
                continue;

            if (bTray && pBtn->mbVisible)
                keys.push_back(pBtn);
            else
                pBtn->SetSegment(ZWinBtn::kSegNone);
        }

        std::sort(keys.begin(), keys.end(), [bVertical](ZWinBtn* a, ZWinBtn* b) { return bVertical ? a->mAreaInParent.top < b->mAreaInParent.top : a->mAreaInParent.left < b->mAreaInParent.left; });
        for (size_t i = 0; i < keys.size(); i++)
        {
            uint32_t nSegment = ZWinBtn::kSegInTray | (bVertical ? ZWinBtn::kSegVertical : 0);
            if (i == 0)
                nSegment |= ZWinBtn::kSegFirst;
            if (i == keys.size() - 1)
                nSegment |= ZWinBtn::kSegLast;
            keys[i]->SetSegment(nSegment);
        }
    }
}

// One text size per row, per authored size class.
//
// A caption has to be fitted to the box it actually got: the type ramp is measured in thousandths of gM,
// and gM is the window's height, so a font from the ramp has no idea how wide the panel made the button,
// and in a tall narrow window captions would break mid-word.
//
// Fitting each button only against its own box would give every caption in the row a slightly different
// size. So fit each button, then give the whole class the smallest result.
//
// A class is (row, authored size): buttons the layout asked to be the same size stay the same size as each
// other, and buttons deliberately sized differently (the big "?" against the small toggles) are left in
// their own class.
void ZWinPanel::FitCaptions()
{
    struct FitEntry
    {
        ZWinBtn* pBtn;
        int32_t  row;
        int64_t  authored;
    };

    std::vector<FitEntry> entries;

    // mRegistered only. The raw ZWin* this scan collects needs no lock of its own, because a panel's
    // children are created during Init and destroyed only when the panel itself shuts down (see
    // mPanelLayout). mRegistered does need one: an owner may change an element's width on a live panel
    // (SetElementAspect), and this walks the vector end to end from a different thread.
    //
    // LOCK ORDER: this sits outside the caption lock CaptionFitScalePoints takes, which is innermost by
    // construction (see ZWinBtn.h). UpdateUI already holds this when it calls us, recursively.
    const std::lock_guard<std::recursive_mutex> layoutLock(mLayoutMutex);

    // Cheap change detection, because this can't be done once at layout time: caption text arrives
    // separately and later (ParseRow doesn't read a caption for a <radio>; an app posts set_caption,
    // handled on each button's own thread). So Process() calls this too, and the signature keeps that poll
    // free unless a caption, a button's box, or an authored size actually changed.
    size_t nSignature = 0;
    auto Mix = [&nSignature](size_t v) { nSignature = nSignature * 1000003 + v + 1; };

    for (auto& r : mRegistered)
    {
        if (!r.isbutton)
            continue;

        ZWin* pWin = GetChildWindowByWinName(r.winname);
        if (!pWin)
            continue;

        ZWinBtn* pBtn = (ZWinBtn*)pWin;

        // Through the accessors, never at mCaption directly: this is another window's member, written on
        // that window's own thread, and a caption can reallocate mid-measure.
        //
        // Hashed, not copied, because this block runs on every Process() pass purely to find out whether
        // anything changed. The one copy happens in CaptionFitScalePoints, below, which only runs when
        // something did.
        if (pBtn->CaptionEmpty())
            continue;       // icon-only button, or its caption has not been pushed in yet

        const ZRect& rBtn = pWin->mAreaInParent;
        if (rBtn.Width() <= 0 || rBtn.Height() <= 0)
            continue;

        const int64_t nAuthored = pBtn->CaptionAuthoredScalePoints();

        Mix(pBtn->CaptionHash());
        Mix((size_t)rBtn.Width());
        Mix((size_t)rBtn.Height());
        Mix((size_t)nAuthored);

        entries.push_back({ pBtn, r.row, nAuthored });
    }

    if (nSignature == mnCaptionFitSignature)
        return;
    mnCaptionFitSignature = nSignature;

    // key: (row, authored scale points) -> smallest scale that fits every member of that class
    map<pair<int32_t, int64_t>, int64_t> classFit;

    for (auto& e : entries)
    {
        const ZRect& rBtn = e.pBtn->mAreaInParent;

        const int64_t nFit = e.pBtn->CaptionFitScalePoints(rBtn.Width(), rBtn.Height());
        if (nFit <= 0)
            continue;

        const pair<int32_t, int64_t> key(mbUniformCaptions ? 0 : e.row, e.authored);

        auto it = classFit.find(key);
        if (it == classFit.end())
            classFit[key] = nFit;
        else
            it->second = min(it->second, nFit);
    }

    for (auto& e : entries)
    {
        auto it = classFit.find(pair<int32_t, int64_t>(mbUniformCaptions ? 0 : e.row, e.authored));
        if (it != classFit.end())
            e.pBtn->ApplyCaptionFit(it->second);
    }
}

void ZWinPanel::SetRelativeArea(const ZGUI::RA_Descriptor& rad)
{
    mRAD = rad;
    UpdateUI();
}


bool ZWinPanel::OnParentAreaChange()
{
    if (!mpSurface)
        return false;

    ZWin::OnParentAreaChange();
    UpdateUI();

    return true;
}

void ZWinPanel::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = gDefaultPanelStyle;

    // The layout reads mStyle's padding and the grouping style's, and the type ramp moved if this came from
    // a resize, so the row fit has to be redone before the children are told to restyle.
    if (mpSurface)
        UpdateUI();

    ZWin::ComputeLooks();
}

void ZWinPanel::SetVisible(bool bVisible)
{
    mbSetVisibility = bVisible;
    UpdateVisibility();
}

string ZWinPanel::ResolveTokens(std::string full)
{
    for (size_t i = 0; i < full.size(); i++)
    {
        if (full[i] == '\'' || full[i] == '\"')
        {
            // Skip what is enclosed. One with no partner is only a character: the apostrophe in a
            // folder's name, say.
            const size_t nMatch = (size_t)SH::FindMatching(full, (int64_t)i);
            if (nMatch != string::npos && nMatch > i)
                i = nMatch;
        }
        else if (full[i] == '$')
        {
            for (size_t j = i+1; j < full.size(); j++)
            {
                if (full[j] == '$')
                {
                    string sToken = full.substr(i+1, j - i - 1);    // pull token name
                    if (!sToken.empty())
                    {
                        string sValue = ResolveToken(sToken);
                        if (!sValue.empty())
                        {
                            string sNew = full.substr(0, i);
                            sNew += sValue;
                            sNew += full.substr(j + 1);
                            full = sNew;
                            i += sValue.length() - 1;       // to the value's last character: what it holds isn't read as tokens or quotes
                            break;
                        }
                    }
                }
            }
        }
    }

    return full;
}


string ZWinPanel::ResolveToken(std::string token)
{
    string sGroup;
    SH::SplitToken(sGroup, token, "/");     // in case token is passed in as "group/key"
    string sKey;
    if (token.empty())
    {
        sKey = sGroup;
        if (gRegistry.contains(sKey) && gRegistry[sKey].is_string())
            return gRegistry[sKey];

        return "";
    }

    string sValue;
    if (!gRegistry.Get(sGroup, sKey, sValue))
    {
        ZWARNING("Unable to lookup registry group:", sGroup, " key:", sKey);
    }

    return sValue;
}


ZWinPopupPanelBtn::ZWinPopupPanelBtn()
{
    mpWinPanel = nullptr;
    panelRAD = gDefaultRAD;
}

ZWinPopupPanelBtn::~ZWinPopupPanelBtn()
{
    Shutdown();
}

bool ZWinPopupPanelBtn::Init()
{
    return ZWinBtn::Init();
}

bool ZWinPopupPanelBtn::Shutdown()
{
    mpWinPanel = nullptr;

    return ZWinBtn::Shutdown();
}

bool ZWinPopupPanelBtn::OnMouseUpL(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        ReleaseCapture();
        if (x > 0 && x < mAreaInParent.Width() && y > 0 && y < mAreaInParent.Height())
        {
            TogglePanel();
        }

        mDrawState = kUp;
        Invalidate();

        return true;
    }

    return ZWin::OnMouseUpL(x, y);
}

void ZWinPopupPanelBtn::TogglePanel()
{
    ZWin* pTop = GetTopWindow();
    assert(pTop);
    assert(!mPanelLayout.empty());

    if (!mpWinPanel)
    {
        mpWinPanel = new ZWinPanel();
        mpWinPanel->SetDropShadow();
        mpWinPanel->mPanelLayout = mPanelLayout;
        mpWinPanel->mRAD = panelRAD;
        pTop->ChildAdd(mpWinPanel, false);
        assert(!mpWinPanel->IsSet(ZWinPanel::kCloseOnButton));
    }

    UpdateUI();
    mpWinPanel->SetVisible(!mpWinPanel->mbVisible);

    // A menu's rows don't exist until it is first opened, so a state sent to one before then (an enable, a
    // tint) went nowhere. Announced, so the owner can set them now.
    if (mpWinPanel->mbVisible)
        gMessageSystem.Post(ZMessage("popup_shown", "id", msWinName));
}

void ZWinPopupPanelBtn::PaintOverlay()
{
    // Centered under the icon, in the margin the icon inset leaves below it. A key with a caption and no
    // icon has it centered in the same margin at the bottom of the face.
    const ZRect rFace(FaceRect());
    const double fH = (double)mAreaLocal.Height();
    double fAbove = rFace.bottom - fH * 0.16;
    double fMidX = (rFace.left + rFace.right) / 2.0;
    if (!mSVGImage.imageFilename.empty())
    {
        const ZRect rIcon(mSVGImage.RenderRect());     // where Paint just drew it, pressed or not
        fAbove = (double)rIcon.bottom;
        fMidX = (rIcon.left + rIcon.right) / 2.0;
    }

    const double fMargin = std::max<double>(0.0, rFace.bottom - fAbove);
    const double fTriH = std::max(3.0, std::min(fMargin * 0.5, fH * 0.09));
    const double fW = fTriH / 0.55;
    const double fTop = fAbove + (fMargin - fTriH) / 2.0;
    const double fBottom = fTop + fTriH;
    const double fLeft = fMidX - fW / 2.0;
    const double fRight = fMidX + fW / 2.0;

    const ZRect rBounds((int64_t)fLeft, (int64_t)fTop, (int64_t)ceil(fRight), (int64_t)ceil(fBottom));
    const uint32_t nCol = 0xff000000 | gAppPalette.Get(ZGUI::kRoleText);

    // Point-down triangle: at height y the row spans a half-width shrinking linearly to 0 at the tip.
    mpSurface->FillShape(rBounds, nCol, [&](double x, double y)
    {
        if (y < fTop || y > fBottom)
            return false;
        const double fHalf = (fW / 2.0) * (fBottom - y) / (fBottom - fTop);
        return fabs(x - fMidX) <= fHalf;
    });
}

bool ZWinPopupPanelBtn::OnParentAreaChange()
{
    if (!mpSurface)
        return false;

    UpdateUI();
    return ZWin::OnParentAreaChange();
}

void ZWinPopupPanelBtn::UpdateUI()
{
    if (mpWinPanel)
    {
        ZWin* pWin = GetTopWindow()->GetChildWindowByWinNameRecursive(panelRAD.referenceWindow);
        assert(pWin);
        if (pWin)
        {
            ZRect ref = pWin->mAreaAbsolute;
            // The descriptor's limits too, the same as a panel placing itself (ZWinPanel::UpdateUI). A menu
            // sized in pixels from its own contents pins both, as a ratio of this button alone would narrow
            // it whenever a crowded bar narrows the button, and its captions wouldn't fit.
            ZRect r = ZGUI::Align(mpWinPanel->mAreaAbsolute, ref, (ZGUI::ePosition)panelRAD.alignment, 0, 0, panelRAD.wRatio, panelRAD.hRatio, panelRAD.minWidth, panelRAD.minHeight, panelRAD.maxWidth, panelRAD.maxHeight);

            // Never narrower than the button it hangs from, growing away from the edge it is aligned to.
            if (r.Width() < ref.Width())
            {
                if (panelRAD.alignment & ZGUI::R)
                    r.left = r.right - ref.Width();
                else
                    r.right = r.left + ref.Width();
            }
            mpWinPanel->SetArea(r);
        }
    }
}

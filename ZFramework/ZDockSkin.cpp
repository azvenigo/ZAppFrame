#include "ZDockSkin.h"
#include "ZFont.h"
#include <algorithm>
#include <format>
#include <map>
#include <mutex>

using namespace std;

namespace ZGUI
{
    namespace Dock
    {
        eSkin gSkinChoice = kSkinAuto;
        bool  gActive = false;

        eSkin Skin()
        {
            if (gSkinChoice != kSkinAuto)
                return gSkinChoice;
            return (gFinish == kFinishStudio) ? kSkinStudio : kSkinDock;
        }

        const char* SkinName(eSkin skin)
        {
            switch (skin)
            {
            case kSkinStudio:   return "Studio";
            case kSkinDock:     return "Dock";
            default:            return "Auto";
            }
        }

        namespace
        {
            const string kFace("Segoe UI");
            const string kEllipsis("\xE2\x80\xA6");

            inline uint32_t Opaque(uint32_t c) { return 0xff000000 | c; }

            // Toward the color's own end (deeper) or toward contrast (lifted), by percent: Shade() in finer
            // steps.
            uint32_t Deep(uint32_t c, int64_t nPct) { return MixCol(Opaque(c), IsDarkCol(c) ? 0xff000000 : 0xffffffff, (int32_t)nPct); }
            uint32_t Lift(uint32_t c, int64_t nPct) { return MixCol(Opaque(c), IsDarkCol(c) ? 0xffffffff : 0xff000000, (int32_t)nPct); }

            // Lucide-style outlines on a 24 grid: stroke 1.75, round caps and joins.
            const map<string, string>& IconPaths()
            {
                static const map<string, string> paths =
                {
                    { "eye",        R"(<path d="M2 12s3.5-7 10-7 10 7 10 7-3.5 7-10 7S2 12 2 12z"/><circle cx="12" cy="12" r="3"/>)" },
                    { "pointer",    R"(<path d="M5 3l14 7-6.2 1.8L10 18z"/>)" },
                    { "wheel",      R"(<rect x="7.5" y="4" width="9" height="16" rx="4.5"/><path stroke-width="2.25" d="M12 7.75v3"/><path d="M4 9l-3 3 3 3M20 9l3 3-3 3"/>)" },    // a mouse, and left and right
                    { "move",       R"(<path d="M5 9l-3 3 3 3M9 5l3-3 3 3M15 19l-3 3-3-3M19 9l3 3-3 3M2 12h20M12 2v20"/>)" },
                    { "search",     R"(<circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3"/>)" },
                    { "crop",       R"(<path d="M6 2v14a2 2 0 0 0 2 2h14"/><path d="M18 22V8a2 2 0 0 0-2-2H2"/>)" },
                    { "clarity",    R"(<path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z"/><path d="M14 2v6h6"/><circle cx="12" cy="14.5" r="4"/><path fill="currentColor" stroke="none" d="M12 10.5a4 4 0 0 1 0 8z"/>)" },   // a page, and contrast
                    { "straighten", R"(<path d="M2 20h20"/><path d="M6.5 16.5L4 7.2l12.6-3.4 2.5 9.3z"/>)" },
                    { "resize",     R"(<path d="M3 11V5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2h-6"/><rect x="3" y="15" width="6" height="6" rx="1"/><path d="M12 12l5-5M12.5 7H17v4.5"/>)" },
                    { "wand",       R"(<path d="M4 20L14.5 9.5"/><path d="M17 3v5M14.5 5.5h5M20 12v3M18.5 13.5h3M9 3.5v3M7.5 5h3"/>)" },
                    { "rotate",     R"(<path d="M21 12a9 9 0 1 1-3-6.7L21 8"/><path d="M21 3v5h-5"/>)" },
                    { "rotate_l",   R"(<path d="M3 12a9 9 0 1 0 3-6.7L3 8"/><path d="M3 3v5h5"/>)" },
                    { "image",      R"(<rect x="3" y="3" width="18" height="18" rx="2"/><circle cx="9" cy="9" r="2"/><path d="M21 15l-5-5L5 21"/>)" },
                    { "compare",    R"(<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M12 4v16"/>)" },
                    { "grid",       R"(<rect x="3" y="3" width="7" height="7" rx="1"/><rect x="14" y="3" width="7" height="7" rx="1"/><rect x="14" y="14" width="7" height="7" rx="1"/><rect x="3" y="14" width="7" height="7" rx="1"/>)" },
                    { "info",       R"(<circle cx="12" cy="12" r="9.5"/><path d="M12 16.5v-5M12 7.8h.01"/>)" },
                    { "folder",     R"(<path d="M20 19a2 2 0 0 0 2-2V8.5a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.7-.9L9.6 4.4A2 2 0 0 0 7.9 3.5H4a2 2 0 0 0-2 2V17a2 2 0 0 0 2 2z"/>)" },
                    { "folder_up",  R"(<path d="M20 19a2 2 0 0 0 2-2V8.5a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.7-.9L9.6 4.4A2 2 0 0 0 7.9 3.5H4a2 2 0 0 0-2 2V17a2 2 0 0 0 2 2z"/><path d="M12 16v-6M9 12.5l3-3 3 3"/>)" },
                    { "drives",     R"(<path d="M22 12H2"/><path d="M5.5 5.1L2 12v6a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2v-6l-3.5-6.9A2 2 0 0 0 16.8 4H7.2a2 2 0 0 0-1.7 1.1z"/><path d="M6 16h.01M10 16h.01"/>)" },
                    { "star",       R"(<path d="M12 2.5l2.9 5.9 6.6 1-4.8 4.6 1.1 6.5L12 17.4l-5.8 3.1 1.1-6.5-4.8-4.6 6.6-1z"/>)" },
                    { "check",      R"(<path d="M20 6L9 17l-5-5"/>)" },
                    { "x",          R"(<path d="M18 6L6 18M6 6l12 12"/>)" },
                    { "fullscreen", R"(<path d="M3.5 9V3.5H9M15 3.5h5.5V9M20.5 15v5.5H15M9 20.5H3.5V15"/>)" },     // corners out
                    { "windowed",   R"(<path d="M9 3.5V9H3.5M20.5 9H15V3.5M15 20.5V15h5.5M3.5 15H9v5.5"/>)" },     // corners in
                    { "chev_r",     R"(<path d="M9 18l6-6-6-6"/>)" },
                    // A monitor with its number on it: sends panels there.
                    { "screen_1",   R"(<rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/><path d="M10.7 8.2L12.4 7v6.6"/>)" },
                    { "screen_2",   R"(<rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/><path d="M10 8.4a2 2 0 0 1 4 .2c0 1.7-4 2.9-4 5h4.1"/>)" },
                    { "screen_3",   R"(<rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/><path d="M10 7h4l-2.3 2.6a2 2 0 1 1-1.8 3.2"/>)" },
                    { "screen_4",   R"(<rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/><path d="M13.2 13.6V7L9.8 11.6h4.6"/>)" },
                    { "chev_l",     R"(<path d="M15 18l-6-6 6-6"/>)" },
                    { "chev_d",     R"(<path d="M6 9l6 6 6-6"/>)" },
                    { "chev_u",     R"(<path d="M18 15l-6-6-6 6"/>)" },
                    { "up_l",       R"(<path d="M7 17V7h10"/><path d="M17 17L7 7"/>)" },
                    { "arrow_l",    R"(<path d="M19 12H5M11 6l-6 6 6 6"/>)" },
                    { "arrow_r",    R"(<path d="M5 12h14M13 6l6 6-6 6"/>)" },
                    { "pin",        R"(<path d="M12 17v5"/><path d="M9 10.8a2 2 0 0 1-1.1 1.8l-1.8.9A2 2 0 0 0 5 15.2V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.8a2 2 0 0 0-1.1-1.8l-1.8-.9A2 2 0 0 1 15 10.8V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z"/>)" },
                    { "histogram",  R"(<path d="M3 20h18"/><path d="M6 20v-5M10 20V8M14 20v-9M18 20V5"/>)" },
                    { "faceoff",    R"(<g fill="currentColor" stroke="none"><circle cx="4.5" cy="9.75" r="3.25"/><path d="M0 22v-3.5a4.5 4.5 0 0 1 9 0V22Z"/><circle cx="19.5" cy="9.75" r="3.25"/><path d="M15 22v-3.5a4.5 4.5 0 0 1 9 0V22Z"/><path d="M13.75 1.5 9.75 11.25h2.75L10.25 22.5l4.25-12.25h-2.75Z"/></g>)" },   // two people, a bolt between: solid and filling the grid, to hold up small
                    { "podium",     R"(<path d="M3 21h18"/><path d="M4 21v-7h5v7M9 21V9h6v12M15 21v-9h5v9"/>)" },
                    { "trophy",     R"(<path d="M5 2.5h14v5.5a7 7 0 0 1-14 0z"/><path d="M5 4.5H3.5a1.5 1.5 0 0 0-1.5 1.5c0 2.2 1.6 4 3.6 4.3M19 4.5h1.5A1.5 1.5 0 0 1 22 6c0 2.2-1.6 4-3.6 4.3"/><path d="M12 15v3.5M7.5 21.5h9M9.5 18.5h5"/>)" },    // a place number fits in the bowl, centred on 12,8
                    { "star_fill",  R"(<path fill="currentColor" d="M12 2.5l2.9 5.9 6.6 1-4.8 4.6 1.1 6.5L12 17.4l-5.8 3.1 1.1-6.5-4.8-4.6 6.6-1z"/>)" },
                    { "slideshow",  R"(<rect x="2.5" y="4" width="19" height="13" rx="2"/><path d="M8 21h8"/><path fill="currentColor" d="M10 7.8v5.4l4.6-2.7z"/>)" },
                    { "file",       R"(<path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z"/><path d="M14 2v6h6"/>)" },
                    { "film",       R"(<rect x="2" y="3" width="20" height="18" rx="2"/><path d="M7 3v18M17 3v18M2 8h5M2 16h5M17 8h5M17 16h5"/>)" },
                    { "settings",   R"(<path d="M12.22 2h-.44a2 2 0 0 0-2 2v.18a2 2 0 0 1-1 1.73l-.43.25a2 2 0 0 1-2 0l-.15-.08a2 2 0 0 0-2.73.73l-.22.38a2 2 0 0 0 .73 2.73l.15.1a2 2 0 0 1 1 1.72v.51a2 2 0 0 1-1 1.74l-.15.09a2 2 0 0 0-.73 2.73l.22.38a2 2 0 0 0 2.73.73l.15-.08a2 2 0 0 1 2 0l.43.25a2 2 0 0 1 1 1.73V20a2 2 0 0 0 2 2h.44a2 2 0 0 0 2-2v-.18a2 2 0 0 1 1-1.73l.43-.25a2 2 0 0 1 2 0l.15.08a2 2 0 0 0 2.73-.73l.22-.39a2 2 0 0 0-.73-2.73l-.15-.08a2 2 0 0 1-1-1.74v-.5a2 2 0 0 1 1-1.74l.15-.09a2 2 0 0 0 .73-2.73l-.22-.38a2 2 0 0 0-2.73-.73l-.15.08a2 2 0 0 1-2 0l-.43-.25a2 2 0 0 1-1-1.73V4a2 2 0 0 0-2-2z"/><circle cx="12" cy="12" r="3"/>)" },
                    { "adjust",     R"(<path d="M3 6h9M17 6h4M3 12h3M11 12h10M3 18h10M18 18h3"/><circle cx="14.5" cy="6" r="2.5"/><circle cx="8.5" cy="12" r="2.5"/><circle cx="15.5" cy="18" r="2.5"/>)" },     // sliders
                    { "menu",       R"(<path d="M4 6h16M4 12h16M4 18h16"/>)" },
                    { "triage",     R"(<path d="M12 2v7M9 6l3 3 3-3"/><path d="M3 13v7h5v-7M9.5 13v7h5v-7M16 13v7h5v-7"/>)" },     // one image, dropped into one of three bins
                    { "organize",   R"(<g stroke-linecap="butt" stroke-linejoin="miter"><rect x="6.5" y="2" width="11" height="8.5"/><path d="M12 10.5V14M4.5 14h15M4.5 13.125V16.5M19.5 13.125V16.5M12 14v2.5"/></g><g fill="currentColor" stroke="none"><rect x="1.5" y="16.5" width="6" height="5.5"/><rect x="9" y="16.5" width="6" height="5.5"/><rect x="16.5" y="16.5" width="6" height="5.5"/></g>)" },   // a photo, branching into its folders: solid bins and full strokes, to hold up small
                    { "dock_l",     R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M9 3v18"/>)" },
                    { "dock_r",     R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M15 3v18"/>)" },
                    { "dock_b",     R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M3 15h18"/>)" },
                    // Shown: the panel's part hatched, so on stands apart from off at a glance.
                    { "dock_l_on",  R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M9 3v18"/><path stroke-width="1.25" d="M3 7L7 3M3 11L9 5M3 15L9 9M3 19L9 13M5 21L9 17"/>)" },
                    { "dock_r_on",  R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M15 3v18"/><path stroke-width="1.25" d="M15 7L19 3M15 11L21 5M15 15L21 9M15 19L21 13M17 21L21 17"/>)" },
                    { "dock_b_on",  R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M3 15h18"/><path stroke-width="1.25" d="M3 17L5 15M3 21L9 15M7 21L13 15M11 21L17 15M15 21L21 15M19 21L21 19"/>)" },
                    { "minimize",   R"(<path d="M5 18h14"/>)" },
                    { "layout",     R"(<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M3 9h18M9 21V9"/>)" },
                    { "external",   R"(<path d="M15 3h6v6M10 14L21 3M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6"/>)" },
                    { "globe",      R"(<circle cx="12" cy="12" r="9.5"/><path d="M2.5 12h19M12 2.5c2.7 2.6 4 5.8 4 9.5s-1.3 6.9-4 9.5c-2.7-2.6-4-5.8-4-9.5s1.3-6.9 4-9.5z"/>)" },
                    { "clock",      R"(<circle cx="12" cy="12" r="9.5"/><path d="M12 7v5l3.5 2"/>)" },
                    { "camera",     R"(<path d="M14.5 4h-5L7 7H4a2 2 0 0 0-2 2v9a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2V9a2 2 0 0 0-2-2h-3z"/><circle cx="12" cy="13" r="3"/>)" },
                    { "lens",       R"(<path d="M5 3.5h14v5.5l-2 2v9.5H7V11L5 9z"/><path d="M5 9h14M7 15.5h10"/>)" },
                    { "aperture",   R"(<circle cx="12" cy="12" r="9.5"/><path d="M14.3 8l5.5 9.4M9.7 8h11M7.4 12l5.5-9.4M9.7 16L4.2 6.6M14.3 16h-11M16.6 12l-5.5 9.4"/>)" },
                    { "trash",      R"(<path d="M3 6h18M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"/>)" },
                    { "shuffle",    R"(<path d="M16 3h5v5M4 20L21 3M21 16v5h-5M15 15l6 6M4 4l5 5"/>)" },
                    { "pen",        R"(<path d="M12 20h9"/><path d="M16.5 3.5a2.1 2.1 0 0 1 3 3L7 19l-4 1 1-4z"/>)" },
                    { "explore",    R"(<g fill="currentColor" stroke="none"><rect x="2" y="2" width="4.6" height="4.6" rx=".8"/><rect x="8.2" y="2" width="4.6" height="4.6" rx=".8"/><rect x="14.4" y="2" width="4.6" height="4.6" rx=".8"/><rect x="2" y="8.2" width="4.6" height="4.6" rx=".8"/><rect x="2" y="14.4" width="4.6" height="4.6" rx=".8"/><path d="M9 8.2h3.8v.41A7.4 7.4 0 0 0 8.61 12.8H8.2V9a.8.8 0 0 1 .8-.8z"/></g><circle cx="15.5" cy="15.5" r="5"/><path d="M22.25 22.25L19.04 19.04"/>)" },    // a contact sheet, and a lens
                    { "unsorted",   R"(<path stroke-width="1.9" d="M8.86 4.11h.01M11.71 3.55h.01M14.56 3.43h.01M15.83 5.9h.01M5.44 16.57h.01M4.17 14.1h.01M3.62 11.24h.01M3.06 8.38h.01M3.31 5.62h.01M6 4.67h.01M14.5 9h.01M17.41 9h.01M20.23 9.42h.01M21 12.09h.01M21 15h.01M21 17.91h.01M20.23 20.58h.01M17.41 21h.01M14.5 21h.01M11.59 21h.01M8.77 20.58h.01M8 17.91h.01M8 15h.01M8 12.09h.01M8.77 9.42h.01M11.59 9h.01"/>)" },    // a pile of photos, in outline
                    { "dot",        R"(<circle cx="12" cy="12" r="3.5"/>)" },
                    { "locate",     R"(<circle cx="12" cy="12" r="7"/><circle cx="12" cy="12" r="2"/><path d="M12 2v3M12 19v3M2 12h3M19 12h3"/>)" },
                    { "die",        R"(<rect x="3" y="3" width="18" height="18" rx="4"/><g fill="currentColor" stroke="none"><circle cx="8" cy="8" r="1.75"/><circle cx="16" cy="8" r="1.75"/><circle cx="12" cy="12" r="1.75"/><circle cx="8" cy="16" r="1.75"/><circle cx="16" cy="16" r="1.75"/></g>)" },
                    { "sort",       R"(<path d="M3 6h13M3 12h9M3 18h5M17 10V20M14 17l3 3 3-3"/>)" },
                    { "flip",       R"(<path d="M12 3v18"/><path d="M8 7l-5 5 5 5zM16 7l5 5-5 5z"/>)" },
                    { "flip_v",     R"(<path d="M3 12h18"/><path d="M7 8l5-5 5 5zM7 16l5 5 5-5z"/>)" },
                    { "filter",     R"(<path d="M3 4h18l-7 8.5V19l-4 2v-8.5z"/>)" },
                    { "meh",        R"(<circle cx="12" cy="12" r="9.5"/><path d="M9 9.5v1M15 9.5v1M8.5 15.5h7"/>)" },
                    { "save",       R"(<path d="M5 3.5H16.5L20.5 7.5V19A1.5 1.5 0 0 1 19 20.5H5A1.5 1.5 0 0 1 3.5 19V5A1.5 1.5 0 0 1 5 3.5Z"/><path d="M7.5 3.5V8H15.5V3.5"/><path d="M7 20.5V13.5H17V20.5"/>)" },    // a floppy disk
                    { "copy",       R"(<rect x="9" y="9" width="12" height="12" rx="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/>)" },
                    { "link",       R"(<path d="M10 13a5 5 0 0 0 7.5.5l3-3a5 5 0 0 0-7-7l-1.7 1.7"/><path d="M14 11a5 5 0 0 0-7.5-.5l-3 3a5 5 0 0 0 7 7l1.7-1.7"/>)" },
                    { "upload",     R"(<path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4M17 8l-5-5-5 5M12 3v12"/>)" },
                    { "raw",        R"(<rect x="2.5" y="5" width="19" height="14" rx="2"/><path d="M5.5 15V9h2a1.5 1.5 0 0 1 0 3h-2M7.5 12l1.5 3M11 15l1.2-6 1.2 6M11.4 13h1.6M15.2 9l.7 6 .8-4 .8 4 .7-6"/>)" },
                    { "psd",        R"(<rect x="2.5" y="5" width="19" height="14" rx="2"/><path d="M5 15V9h2a1.5 1.5 0 0 1 0 3H5M14 10a1.8 1.8 0 0 0-1.9-1c-1.1 0-1.8.6-1.8 1.4 0 1.8 3.7 1.2 3.7 3 0 .9-.8 1.6-1.9 1.6-.9 0-1.6-.4-2-1M15.5 15V9h1a3 3 0 0 1 0 6z"/>)" },
                    { "help",       R"(<circle cx="12" cy="12" r="9.5"/><path d="M9.2 9.4a2.85 2.85 0 1 1 4.2 2.5c-.9.5-1.4 1-1.4 2M12 17h.01"/>)" },
                    { "dial",       R"(<path d="M5.3 19.2a9.75 9.75 0 1 1 13.4 0"/><circle cx="12" cy="12.1" r="5.6"/><path d="M12.4 11.7l3.4-3.4"/>)" },     // a knob in its scale
                    { "pdf",        R"(<rect x="2.5" y="5" width="19" height="14" rx="2"/><path d="M5 15V9h2a1.5 1.5 0 0 1 0 3H5M10 15V9h1a3 3 0 0 1 0 6zM16 15V9h3M16 12h2.5"/>)" },
                    { "plus",       R"(<path d="M12 5v14M5 12h14"/>)" },
                    { "minus",      R"(<path d="M5 12h14"/>)" },
                };
                return paths;
            }
        }

        Metrics Measure()
        {
            Metrics m;
            const bool bStudio = Studio();
            m.nText = TextPx(kTextBody);
            const int64_t t = m.nText;

            // Compact: the photo is the point, so the chrome takes what it needs and no more.
            m.nGap = bStudio ? std::max<int64_t>(3, t * 30 / 100) : 1;
            m.nRadius = bStudio ? std::clamp<int64_t>(t / 3, 3, 8) : 0;
            m.nPad = bStudio ? t * 58 / 100 : t * 55 / 100;
            m.nRow = bStudio ? t * 180 / 100 : t * 165 / 100;
            m.nHeader = bStudio ? t * 185 / 100 : t * 175 / 100;
            m.nIcon = std::max<int64_t>(12, t * 115 / 100);
            m.nMenuBar = t * 190 / 100;
            m.nTopBar = bStudio ? t * 190 / 100 : t * 170 / 100;
            m.nRail = bStudio ? t * 270 / 100 : t * 220 / 100;
            m.nRailBtn = bStudio ? t * 220 / 100 : t * 190 / 100;
            m.nStatus = std::max<int64_t>(12, t * 105 / 100);
            m.nLeftDock = bStudio ? t * 160 / 10 : t * 140 / 10;
            m.nRightDock = bStudio ? t * 120 / 10 : t * 112 / 10;
            m.nFilmstrip = bStudio ? t * 80 / 10 : t * 75 / 10;
            return m;
        }

        int64_t KeyRadius()
        {
            return Studio() ? std::max<int64_t>(3, Measure().nRadius - 1) : 0;
        }

        int64_t FloatingRadius()
        {
            return Studio() ? Measure().nRadius : 0;
        }

        Colors Palette()
        {
            Colors c;
            const bool bStudio = Studio();
            const uint32_t base = Opaque(gAppPalette.Get(kRoleBase));
            const bool bDark = IsDarkCol(base);

            c.accent = Opaque(gAppPalette.Get(kRoleAccent));
            c.accentInk = Opaque(gAppPalette.Get(kRoleAccentInk));
            c.text = Opaque(gAppPalette.Get(kRoleText));
            c.dim = MixCol(c.text, base, 30);
            c.faint = MixCol(c.text, base, 55);
            c.title = MixCol(c.text, bDark ? 0xffffffff : 0xff000000, 60);
            c.edge = Opaque(gAppPalette.Get(kRoleBorderSoft));

            if (bStudio)
            {
                // Light: white cards on a gray ground, so the panels still read as cards.
                c.frame = bDark ? Deep(base, 22) : Lift(base, 6);
                c.panel = bDark ? Lift(base, 4) : Deep(base, 80);
                c.header = c.panel;
                c.tab = c.panel;
                c.well = bDark ? Deep(base, 30) : Lift(base, 3);
                c.border = bDark ? Lift(base, 11) : Lift(base, 11);
                c.status = c.frame;         // it sits back with the frame
                c.statusInk = c.faint;
            }
            else
            {
                c.frame = bDark ? Deep(base, 40) : Deep(base, 22);
                c.panel = base;
                c.header = bDark ? Deep(base, 18) : Deep(base, 9);
                c.tab = base;
                c.well = bDark ? Deep(base, 25) : Deep(base, 12);
                c.border = bDark ? Lift(base, 9) : Deep(base, 14);
                c.status = bDark ? Deep(base, 30) : Deep(base, 14);
                c.statusInk = c.faint;
            }

            c.hover = Lift(c.panel, bDark ? 6 : 4);
            c.select = MixCol(c.panel, c.accent, bStudio ? (bDark ? 26 : 16) : (bDark ? 38 : 24));
            c.selectText = bStudio ? c.text : (bDark ? 0xffffffff : c.text);

            c.star = bDark ? 0xfff5c542 : 0xffd09a10;
            c.ok = bDark ? 0xff8fa6bd : 0xff5d7189;     // slate: neither praise nor a warning
            c.del = bDark ? 0xffe8615a : 0xffcc3a33;
            return c;
        }

        int64_t TextPoints(eTextRole role)
        {
            // Captions carry the values here (file, exposure, counts), so they sit near body size.
            if (role == kTextCaption)
                return TextScalePoints(kTextBody) * 116 / 100;
            return TextScalePoints(role) * 125 / 100;
        }

        int64_t TextPx(eTextRole role)
        {
            return TextPoints(role) * gM / 1000;
        }

        ZGUI::Style Text(eTextRole role, uint32_t nCol, ePosition pos, int64_t nWeight, int64_t nPct)
        {
            return ZGUI::Style(ZFontParams(kFace, TextPoints(role) * nPct / 100, nWeight < 0 ? TextWeight(role) : nWeight), ZTextLook(ZTextLook::kNormal, nCol, nCol), pos);
        }

        int64_t TextW(const string& s, eTextRole role, int64_t nWeight, int64_t nPct)
        {
            return Text(role, 0, LC, nWeight, nPct).Font()->StringWidth(s);
        }

        string Fit(const string& s, tZFontPtr pFont, int64_t nMaxW)
        {
            if (!pFont || pFont->StringWidth(s) <= nMaxW)
                return s;

            string sFit(s);
            while (!sFit.empty() && pFont->StringWidth(sFit + kEllipsis) > nMaxW)
            {
                sFit.pop_back();
                while (!sFit.empty() && ((uint8_t)sFit.back() & 0xC0) == 0x80)
                    sFit.pop_back();
                if (!sFit.empty() && (uint8_t)sFit.back() >= 0xC0)
                    sFit.pop_back();
            }
            return sFit + kEllipsis;
        }

        string FitMiddle(const string& s, eTextRole role, int64_t nPct, int64_t nMaxW)
        {
            if (TextW(s, role, -1, nPct) <= nMaxW)
                return s;

            auto Inside = [&s](size_t n) { return n < s.size() && ((unsigned char)s[n] & 0xC0) == 0x80; };     // within a UTF-8 character
            string sFit;
            for (size_t nKeep = s.size() - 1; nKeep > 0; nKeep--)
            {
                size_t nHead = nKeep / 3;
                size_t nTail = s.size() - (nKeep - nHead);
                while (nHead > 0 && Inside(nHead))
                    nHead--;
                while (Inside(nTail))
                    nTail++;
                sFit = s.substr(0, nHead) + "..." + s.substr(nTail);
                if (TextW(sFit, role, -1, nPct) <= nMaxW)
                    break;
            }
            return sFit;
        }

        int64_t DrawLabel(ZBuffer* pDst, const string& s, const ZRect& r, eTextRole role, uint32_t nCol, ePosition pos, int64_t nWeight, int64_t nPct)
        {
            if (!pDst || s.empty() || r.Width() <= 0)
                return 0;
            ZGUI::Style style(Text(role, nCol, pos, nWeight, nPct));
            tZFontPtr pFont(style.Font());
            const string sFit(Fit(s, pFont, r.Width()));
            pFont->DrawText(pDst, sFit, r, &style);
            return pFont->StringWidth(sFit);
        }

        tZBufferPtr Icon(const string& sName, int64_t nSize, uint32_t nCol)
        {
            static std::mutex cacheMutex;
            static map<string, tZBufferPtr> cache;

            if (nSize <= 0)
                return nullptr;

            const string sKey(std::format("{}/{}/{:08x}", sName, nSize, nCol | 0xff000000));
            const lock_guard<std::mutex> lock(cacheMutex);
            auto it = cache.find(sKey);
            if (it != cache.end())
                return it->second;

            const auto& paths = IconPaths();
            auto pathIt = paths.find(sName);
            if (pathIt == paths.end())
                return nullptr;

            const string sCol(std::format("#{:06x}", nCol & 0x00ffffff));
            const bool bFilled = false;
            const string sSVG = std::format(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" color="{}" fill="{}" stroke="{}" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round">{}</svg>)",
                sCol, bFilled ? sCol : string("none"), sCol, pathIt->second);

            tZBufferPtr pIcon(new ZBuffer());
            pIcon->Init(nSize, nSize);
            if (!pIcon->LoadFromSVGData(sSVG))
                pIcon = nullptr;

            if (cache.size() > 600)
                cache.clear();
            cache[sKey] = pIcon;
            return pIcon;
        }

        void DrawIcon(ZBuffer* pDst, const string& sName, const ZRect& r, uint32_t nCol, int64_t nSize)
        {
            if (!pDst)
                return;
            if (nSize <= 0)
                nSize = std::min(r.Width(), r.Height());
            tZBufferPtr pIcon(Icon(sName, nSize, nCol));
            if (!pIcon)
                return;

            const ZRect rSrc(pIcon->GetArea());
            ZRect rDst(rSrc);
            rDst.Offset(r.left + (r.Width() - rSrc.Width()) / 2, r.top + (r.Height() - rSrc.Height()) / 2);

            const uint32_t nAlpha = (nCol >> 24) & 0xff;
            if (nAlpha == 0xff || nAlpha == 0)
                pDst->Blt(pIcon.get(), rSrc, rDst);
            else
                pDst->BltAlpha(pIcon.get(), rSrc, rDst, nAlpha);
        }

        void FillRect(ZBuffer* pDst, const ZRect& r, uint32_t nCol)
        {
            if (!pDst || r.Width() <= 0 || r.Height() <= 0)
                return;
            ZRect rFill(r);
            if ((nCol >> 24) == 0xff)
                pDst->Fill(nCol, &rFill);
            else
                pDst->FillAlpha(nCol, &rFill);
        }

        void Hairline(ZBuffer* pDst, int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint32_t nCol)
        {
            FillRect(pDst, ZRect(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1) + 1, std::max(y0, y1) + 1), nCol);
        }

        void Outline(ZBuffer* pDst, const ZRect& r, uint32_t nCol, int64_t nWidth)
        {
            FillRect(pDst, ZRect(r.left, r.top, r.right, r.top + nWidth), nCol);
            FillRect(pDst, ZRect(r.left, r.bottom - nWidth, r.right, r.bottom), nCol);
            FillRect(pDst, ZRect(r.left, r.top + nWidth, r.left + nWidth, r.bottom - nWidth), nCol);
            FillRect(pDst, ZRect(r.right - nWidth, r.top + nWidth, r.right, r.bottom - nWidth), nCol);
        }

        void Card(ZBuffer* pDst, const ZRect& r, uint32_t nCol, uint32_t nCorners)
        {
            if (!pDst || r.Width() <= 0 || r.Height() <= 0)
                return;

            const Metrics m(Measure());
            if (m.nRadius <= 0)
            {
                FillRect(pDst, r, nCol);
                return;
            }

            // A hairline round it, a shade lighter than the card: the edge catches the light rather
            // than being drawn.
            const Colors c(Palette());
            pDst->FillRounded(r, c.border, m.nRadius, nCorners);
            ZRect rIn(r);
            rIn.Deflate(1, 1);
            pDst->FillRounded(rIn, nCol, std::max<int64_t>(1, m.nRadius - 1), nCorners);
        }

        void Selected(ZBuffer* pDst, const ZRect& r)
        {
            if (!pDst)
                return;
            const Colors c(Palette());
            if (Studio())
            {
                const Metrics m(Measure());
                pDst->FillRounded(r, c.select, std::max<int64_t>(2, m.nRadius - 1));
                PaintGlint(pDst, r);
            }
            else
            {
                FillRect(pDst, r, c.select);
            }
        }

        void Hovered(ZBuffer* pDst, const ZRect& r)
        {
            if (!pDst)
                return;
            const Colors c(Palette());
            const Metrics m(Measure());
            if (m.nRadius > 0)
                pDst->FillRounded(r, c.hover, std::max<int64_t>(2, m.nRadius - 1));
            else
                FillRect(pDst, r, c.hover);
        }

        int64_t ChipWidth(const string& sText)
        {
            ZGUI::Style style(Text(kTextMicro, 0, C, 600));
            return std::max<int64_t>(style.Font()->StringWidth(sText) + TextPx(kTextMicro), TextPx(kTextBody) * 13 / 10);
        }

        void Chip(ZBuffer* pDst, const ZRect& r, const string& sText, uint32_t nInk, uint32_t nBorder, uint32_t nFill)
        {
            if (!pDst)
                return;
            const int64_t nRadius = Studio() ? 3 : 2;
            pDst->FillRounded(r, nBorder, nRadius);
            ZRect rIn(r);
            rIn.Deflate(1, 1);
            pDst->FillRounded(rIn, nFill, nRadius - 1);

            ZGUI::Style style(Text(kTextMicro, nInk, C, 600));
            style.Font()->DrawText(pDst, sText, r, &style);
        }
    }
}

// The list of action modes: one picture drawn into a pcx16 item above the action button.
// Background: Data\MvActLst.bmp (8-bit, 256 colours), a 160x160 sheet drawn for this plugin in the manner of the
// Heroes II panels. Put into the mod's .pac, the game reads it as MvActLst.pcx (a loose Data\MvActLst.pcx works too).
// (leather field, segmented wooden frame, gold studs). It is cut into corners, frame segments and the centre
// texture, and the panel size is a whole number of segments, so no segment is ever cut.
#include "pch.h"
#include <cmath>

namespace switcher
{
namespace
{
constexpr LPCSTR kPanelArt = "MvActLst.pcx"; // MvActLst.bmp, once packed into a .pac
constexpr INT kPad = 4;
constexpr INT kTitleMargins = 2 * (ActionMenu::FRAME + kPad + 2); // of the panel's width, left and right of the title
constexpr INT kIconWidth = 46;
constexpr INT kIconHeight = 36;

struct RowText
{
    LPCSTR key;
    LPCSTR name;
    LPCSTR sub;
};

const RowText &RowTexts(eAction action)
{
    static const RowText texts[] = {
        {"none", "Default action", "The game chooses as usual"},
        {"melee", "Melee attack", "Walk up and attack"},
        {"shoot", "Shoot", "Shoot one enemy stack"},
        {"cast", "Creature spell", "Use the creature's spell"},
        {"move", "Move", "Onto a corpse without raising it"},
        {"return", "Attack and return", "Back to the starting hex"},
        {"no_return", "Attack and stay", "Stay next to the target"},
        {"area_shot", "Area shot", "Aim at a hex (G: on/off)"},
        {"breath", "Breath in place", "Enemies up to 2 hexes away (G)"},
        {"magic_arrow", "Magic arrow", "Magical: shoot a magic arrow"},
        {"custom", "Special ability", ""},
        {"catapult", "Catapult", "Fire at the castle walls"},
        {"first_aid", "First aid", "Heal an allied stack"},
    };
    const INT index = static_cast<INT>(action);
    return texts[index >= 0 && index < static_cast<INT>(eAction::COUNT) ? index : 0];
}
} // namespace

LPCSTR RowName(const ActionRow &row, const H3CombatCreature *stack)
{
    if (row.action == eAction::CUSTOM)
        return row.name.empty() ? Text("row.custom.name", RowTexts(eAction::CUSTOM).name) : row.name.c_str();
    char key[64];
    if (row.action == eAction::CAST && source::CanResurrect(stack))
        return Text("row.resurrect.name", "Resurrect");
    snprintf(key, sizeof(key), "row.%s.name", RowTexts(row.action).key);
    return Text(key, RowTexts(row.action).name);
}

LPCSTR RowSub(const ActionRow &row, const H3CombatCreature *stack)
{
    if (row.action == eAction::CUSTOM)
        return row.sub.c_str();
    char key[64];
    if (row.action == eAction::CAST && source::CanResurrect(stack))
        return Text("row.resurrect.sub", "Raise a fallen ally");
    if (row.action == eAction::AREA_SHOT && stack)
    {
        switch (aoe::GetAreaShotType(stack))
        {
        case aoe::AreaShotType::FIRE:
            return Text("row.area_shot.sub_fire", "Fireball - aim at a hex (G)");
        case aoe::AreaShotType::DEATH:
            return Text("row.area_shot.sub_death", "Death cloud - aim at a hex (G)");
        case aoe::AreaShotType::PHYSICAL:
            return Text("row.area_shot.sub_physical", "Blast - aim at a hex (G)");
        default:
            break;
        }
    }
    if (row.action == eAction::MAGIC_ARROW && stack)
    {
        // "Magical: 5 left, uses 2" - %Y1 the cost, %Y2 what is left
        static std::string text;
        const magical::State m = magical::For(stack);
        ErtValues v;
        v.Set("Y1", m.cost);
        v.Set("Y2", m.duration);
        text = FormatErt(Text("row.magic_arrow.sub", "Magical: %Y2 left, uses %Y1"), v);
        return text.c_str();
    }
    snprintf(key, sizeof(key), "row.%s.sub", RowTexts(row.action).key);
    return Text(key, RowTexts(row.action).sub);
}

INT IconFrame(H3LoadedDef *def, INT icon, INT state)
{
    const INT frames = def && def->groupsCount && def->groups[0] ? static_cast<INT>(def->groups[0]->count) : 0;
    // An icon the DEF does not have: the generic special-ability icon, then the creature spell's.
    for (INT candidate : {icon, ICON_CUSTOM_DEFAULT, static_cast<INT>(eAction::CAST)})
        if (candidate >= 0 && candidate * 3 + 2 < frames)
            return candidate * 3 + state;
    return -1;
}

LPCSTR ActionKey(eAction action)
{
    return RowTexts(action).key;
}

ActionMenu::~ActionMenu()
{
    if (item)
    {
        H3LoadedPcx16 *canvas = item->GetPcx();
        item->SetPcx(nullptr);
        if (canvas)
            canvas->Destroy();
    }
    if (art)
        art->Dereference();
    if (nameFont)
        nameFont->Dereference();
    if (smallFont)
        smallFont->Dereference();
}

INT ActionMenu::HeightFor(size_t rows)
{
    const INT needed = 2 * FRAME + 6 + HEADER + static_cast<INT>(rows) * ROW_HEIGHT + 4 + FOOTER + 4;
    const INT inner = needed - 2 * FRAME;
    return 2 * FRAME + (inner + SEGMENT - 1) / SEGMENT * SEGMENT;
}

namespace
{
// Whether the game can load a picture: already loaded, a loose file, an ERA PNG replacement, or inside one of the
// game's LOD / PAC archives (as API_ErmFunctions checks it). PcxPngExists alone only knows PNG replacements.
bool PictureExists(LPCSTR name)
{
    auto *cached = H3ResourceManager::Get()->FindItem(name);
    if (cached && cached->data.m_item)
        return true;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "Data\\%s", name);
    for (LPCSTR file : {name, static_cast<LPCSTR>(path)})
    {
        const DWORD attributes = GetFileAttributesA(file);
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            return true;
    }
    if (Era::PcxPngExists && Era::PcxPngExists(name))
        return true;
    const int version = **reinterpret_cast<int **>(0x69928C);
    if (version < 0 || version > 3)
        return false;
    const int count = IntAt(DwordAt(0x55AB9F) + version * 24);
    int *indexes = *reinterpret_cast<int **>(DwordAt(0x55AB98) + version * 24);
    const DWORD lods = DwordAt(0x55ABBA) - 4;
    for (int i = 0; i < count; ++i)
        if (reinterpret_cast<H3Lod *>(lods + indexes[i] * sizeof(H3Lod))->FindFileInLod(name))
            return true;
    return false;
}
} // namespace

void ActionMenu::DrawBackground(H3LoadedPcx16 *canvas, INT width, INT h)
{
    if (!artTried)
    {
        artTried = TRUE;
        if (PictureExists(kPanelArt))
            art = H3LoadedPcx::Load(kPanelArt);
        if (art && (art->width != 2 * FRAME + TILE || art->height != 2 * FRAME + TILE))
        {
            art->Dereference();
            art = nullptr;
        }
    }
    if (!art)
    {
        // Without the picture: the game's own panel look.
        canvas->BackgroundRegion(0, 0, width, h, FALSE);
        canvas->SimpleFrameRegion(0, 0, width, h);
        return;
    }
    const INT sheet = 2 * FRAME + TILE;
    // Centre: the tileable texture.
    for (INT y = FRAME; y < h - FRAME; y += TILE)
        for (INT x = FRAME; x < width - FRAME; x += TILE)
            art->DrawToPcx16(FRAME, FRAME, (std::min)(TILE, width - FRAME - x), (std::min)(TILE, h - FRAME - y),
                             canvas, x, y, FALSE);
    // Frame: whole segments, cycling through the sheet's four so neighbours differ.
    const INT segments = TILE / SEGMENT;
    for (INT i = 0, x = FRAME; x < width - FRAME; ++i, x += SEGMENT)
    {
        const INT sx = FRAME + (i % segments) * SEGMENT;
        art->DrawToPcx16(sx, 0, SEGMENT, FRAME, canvas, x, 0, FALSE);
        art->DrawToPcx16(sx, sheet - FRAME, SEGMENT, FRAME, canvas, x, h - FRAME, FALSE);
    }
    for (INT i = 0, y = FRAME; y < h - FRAME; ++i, y += SEGMENT)
    {
        const INT sy = FRAME + (i % segments) * SEGMENT;
        art->DrawToPcx16(0, sy, FRAME, SEGMENT, canvas, 0, y, FALSE);
        art->DrawToPcx16(sheet - FRAME, sy, FRAME, SEGMENT, canvas, width - FRAME, y, FALSE);
    }
    art->DrawToPcx16(0, 0, FRAME, FRAME, canvas, 0, 0, FALSE);
    art->DrawToPcx16(sheet - FRAME, 0, FRAME, FRAME, canvas, width - FRAME, 0, FALSE);
    art->DrawToPcx16(0, sheet - FRAME, FRAME, FRAME, canvas, 0, h - FRAME, FALSE);
    art->DrawToPcx16(sheet - FRAME, sheet - FRAME, FRAME, FRAME, canvas, width - FRAME, h - FRAME, FALSE);
}

void ActionMenu::Render(const std::vector<ActionRow> &rows, const ActionRow *current, LPCSTR title,
                        H3LoadedDef *icons, INT hovered, const H3CombatCreature *stack, bool showNext,
                        INT hoveredOption)
{
    if (!item)
        return;
    rowCount = rows.size();
    if (!nameFont)
        nameFont = H3Font::Load("medfont.fnt");
    if (!smallFont)
        smallFont = H3Font::Load("smalfont.fnt");

    // The title has its line to itself. A long one (creature name with a level, say) makes the list wider, a segment
    // at a time, until the game's own line breaking leaves it on one line.
    char header[256];
    snprintf(header, sizeof(header), Text("menu.title", "%s - actions"), title ? title : "");
    H3Font *const headerFont = nameFont ? nameFont : smallFont;
    INT w = WIDTH;
    while (headerFont && w < MAX_WIDTH && headerFont->GetLinesCountInText(header, w - kTitleMargins) > 1)
        w += SEGMENT;

    const INT h = HeightFor(rows.size());
    H3LoadedPcx16 *canvas = item->GetPcx();
    if (!canvas || h != height || w != width)
    {
        H3LoadedPcx16 *fresh = H3LoadedPcx16::Create(w, h);
        if (!fresh)
            return;
        item->SetPcx(fresh);
        if (canvas)
            canvas->Destroy();
        canvas = fresh;
        width = w;
        height = h;
        item->SetWidth(w);
        item->SetHeight(h);
    }

    DrawBackground(canvas, width, h);
    const INT needed = 6 + HEADER + static_cast<INT>(rows.size()) * ROW_HEIGHT + 4 + FOOTER;
    const INT extra = (h - 2 * FRAME - needed) / 2;
    const INT left = FRAME + kPad;
    const INT right = width - FRAME - kPad;
    INT y = FRAME + 6 + (extra > 0 ? extra : 0);

    if (headerFont)
        canvas->TextDraw(headerFont, header, left + 2, y, width - kTitleMargins, HEADER, eTextColor::HIGHLIGHT,
                         eTextAlignment::MIDDLE_LEFT);
    y += HEADER;
    contentTop = y;

    for (size_t i = 0; i < rows.size(); ++i, y += ROW_HEIGHT)
    {
        const ActionRow &row = rows[i];
        const bool isCurrent = current && row.Is(current->action, current->customId);
        const INT frame = IconFrame(icons, row.Icon(), row.enabled ? 0 : 2);
        if (frame >= 0)
            icons->DrawToPcx16(0, frame, canvas, left + 2, y + 2);
        const eTextColor nameColor = !row.enabled ? eTextColor::GRAY : isCurrent ? eTextColor::HIGHLIGHT
                                                                                    : eTextColor::REGULAR;
        const INT textX = left + 2 + kIconWidth + 8;
        const INT textW = right - textX - 52;
        if (nameFont)
            canvas->TextDraw(nameFont, RowName(row, stack), textX, y + 3, textW, 17, nameColor,
                             eTextAlignment::MIDDLE_LEFT);
        if (smallFont)
        {
            LPCSTR sub = row.enabled || row.reason.empty() ? RowSub(row, stack) : row.reason.c_str();
            canvas->TextDraw(smallFont, sub, textX, y + 21, textW + 40, 15,
                             row.enabled ? eTextColor::REGULAR : eTextColor::GRAY, eTextAlignment::MIDDLE_LEFT);
            if (isCurrent)
                canvas->TextDraw(smallFont, Text("menu.current", "current"), right - 52, y + 3, 34, 17,
                                 eTextColor::HIGHLIGHT, eTextAlignment::MIDDLE_RIGHT);
            if (i < 9)
            {
                const char number[] = {static_cast<char>('1' + i), '\0'};
                canvas->TextDraw(smallFont, number, right - 14, y + 3, 12, 17,
                                 row.enabled ? eTextColor::HIGHLIGHT : eTextColor::GRAY, eTextAlignment::MIDDLE_RIGHT);
            }
        }
        if (isCurrent)
            canvas->DrawFrame(left, y, right - left, ROW_HEIGHT, 255, 255, 0);
        else if (static_cast<INT>(i) == hovered && row.enabled)
            canvas->DrawFrame(left, y, right - left, ROW_HEIGHT, 160, 110, 50);
    }

    y += 4;
    if (smallFont)
    {
        char footer[160];
        snprintf(footer, sizeof(footer), Text("menu.footer", "1-%d: choose, ALT: next, right-click: about"),
                  static_cast<INT>((std::min)(rows.size(), static_cast<size_t>(9))));
        canvas->TextDraw(smallFont, footer, left + 2, y, right - left - 4, 16, eTextColor::REGULAR,
                         eTextAlignment::MIDDLE_CENTER);
    }
    // The button picture option: (o) current action  ( ) next action. Kept for every battle (Runtime ini).
    optionTop = y + 18;
    optionX[0] = left + 78;
    optionX[1] = left + 168;
    optionX[2] = right;
    if (smallFont)
        canvas->TextDraw(smallFont, Text("menu.option", "Button shows:"), left + 2, optionTop, 74, 16,
                         eTextColor::REGULAR, eTextAlignment::MIDDLE_LEFT);
    for (INT option = 0; option < 2; ++option)
    {
        const bool chosen = showNext == (option == 1);
        const INT cx = optionX[option] + 6;
        const INT cy = optionTop + 8;
        // A small round radio button drawn in horizontal spans: ring, and a dot when chosen.
        const BYTE ring = option == hoveredOption ? 255 : 232;
        for (INT dy = -5; dy <= 5; ++dy)
        {
            const INT outer = static_cast<INT>(std::sqrt(30.25 - dy * dy));
            const INT inner = dy * dy <= 12 ? static_cast<INT>(std::sqrt(12.96 - dy * dy)) : -1;
            if (inner < 0)
                canvas->FillRectangle(cx - outer, cy + dy, 2 * outer + 1, 1, ring, 212, 120);
            else
            {
                canvas->FillRectangle(cx - outer, cy + dy, outer - inner, 1, ring, 212, 120);
                canvas->FillRectangle(cx + inner + 1, cy + dy, outer - inner, 1, ring, 212, 120);
            }
        }
        if (chosen)
            for (INT dy = -2; dy <= 2; ++dy)
            {
                const INT half = static_cast<INT>(std::sqrt(6.76 - dy * dy));
                canvas->FillRectangle(cx - half, cy + dy, 2 * half + 1, 1, 255, 255, 0);
            }
        if (smallFont)
            canvas->TextDraw(smallFont,
                             option == 0 ? Text("menu.option_current", "Current") : Text("menu.option_next", "Next"),
                             cx + 9, optionTop, optionX[option + 1] - cx - 11, 16,
                             chosen ? eTextColor::HIGHLIGHT : eTextColor::REGULAR, eTextAlignment::MIDDLE_LEFT);
    }
}

INT ActionMenu::OptionAt(INT x, INT y) const
{
    if (optionTop < 0 || y < optionTop - 2 || y >= optionTop + 18)
        return -1;
    for (INT option = 0; option < 2; ++option)
        if (x >= optionX[option] - 2 && x < optionX[option + 1] - 4)
            return option;
    return -1;
}

INT ActionMenu::RowAt(INT x, INT y) const
{
    if (x < FRAME || x >= width - FRAME || y < contentTop)
        return -1;
    const INT row = (y - contentTop) / ROW_HEIGHT;
    return row >= 0 && row < static_cast<INT>(rowCount) ? row : -1;
}
} // namespace switcher

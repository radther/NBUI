#include "colorpickermenu.hpp"

#include <cmath>

static constexpr int NUM_SLIDERS = 4;

static void decodeColor(uint32_t c, int &r, int &g, int &b, int &a)
{
    auto col = uintToColour(c);
    a = col.a;
    r = col.r;
    g = col.g;
    b = col.b;
}

///////////////////////////////////////////////////////////
// ColorPickerMenu

ColorPickerMenu::ColorPickerMenu(uint32_t initialColor, ValueSetCallback on_set,
                                 std::vector<ColorPreset> presets, std::string label)
    : MenuList(MenuItemType::Custom, label, {}), on_set(std::move(on_set)),
      presets(std::move(presets)), label_(std::move(label)), originalColor_(initialColor)
{
    decodeColor(initialColor, r, g, b, a);
    NEO_List_init(&nav, NEO_LIST_WRAP_NONE);
    int total = NUM_SLIDERS + (int)presets.size();
    NEO_List_set_bounds(&nav, total, total);
    NEO_List_reset(&nav);
}

void ColorPickerMenu::reset(uint32_t color, std::vector<ColorPreset> newPresets, std::string label)
{
    decodeColor(color, r, g, b, a);
    originalColor_ = color;
    presets = std::move(newPresets);
    label_ = std::move(label);
    desc = label_;
    int total = NUM_SLIDERS + (int)presets.size();
    NEO_List_set_bounds(&nav, total, total);
    NEO_List_reset(&nav);
}

uint32_t ColorPickerMenu::currentColor() const
{
    // in rgba format
    return ((r & 0xFF) << 24) | ((g & 0xFF) << 16) | ((b & 0xFF) << 8) | (a & 0xFF);
}

void ColorPickerMenu::applyColor()
{
    if (on_set)
        on_set(currentColor());
}

int ColorPickerMenu::adjustChannel(int delta)
{
    if (nav.selected < 0 || nav.selected >= NUM_SLIDERS)
        return 0;
    int *channels[] = {&r, &g, &b, &a};
    int *channel = channels[nav.selected];
    int next = std::max(0, std::min(255, *channel + delta));
    if (next == *channel)
        return 0;
    *channel = next;
    applyColor();
    return 1;
}

int ColorPickerMenu::horizontal_cb(NEO_List* list, int dir, void* userdata)
{
    (void)list;
    ColorPickerMenu* self = static_cast<ColorPickerMenu*>(userdata);
    return self->adjustChannel(dir);
}

int ColorPickerMenu::shoulder_cb(NEO_List* list, int dir, void* userdata)
{
    (void)list;
    ColorPickerMenu* self = static_cast<ColorPickerMenu*>(userdata);
    return self->adjustChannel(dir * 16);
}

InputReactionHint ColorPickerMenu::handleInput(int &dirty, int &quit)
{
    int total = NUM_SLIDERS + (int)presets.size();
    NEO_List_set_bounds(&nav, total, total);

    if (PAD_justPressed(BTN_B))
    {
        decodeColor(originalColor_, r, g, b, a);
        applyColor();
        dirty = 1;
        quit = 1;
        return NoOp;
    }
    else if (PAD_justPressed(BTN_A))
    {
        originalColor_ = currentColor();
        dirty = 1;
        quit = 1;
        return NoOp;
    }

    NEO_ListHooks hooks = {horizontal_cb, shoulder_cb, this};
    int nav_changed = NEO_List_poll(&nav, &hooks);
    if (nav_changed)
        dirty = 1;

    if (nav.selected >= NUM_SLIDERS)
    {
        int presetIdx = nav.selected - NUM_SLIDERS;
        if (PAD_justPressed(BTN_X) && presetIdx < (int)presets.size())
        {
            const auto &preset = presets[presetIdx];
            decodeColor(preset.color, r, g, b, a);
            applyColor();
            NEO_List_set_selected(&nav, 0);
            dirty = 1;
            return NoOp;
        }
    }

    if (nav_changed || PAD_justRepeated(BTN_UP) || PAD_justRepeated(BTN_DOWN) ||
        PAD_justRepeated(BTN_LEFT) || PAD_justRepeated(BTN_RIGHT) ||
        PAD_justRepeated(BTN_L1) || PAD_justRepeated(BTN_R1))
        return NoOp;
    return Unhandled;
}

static void drawRoundedAlphaRect(SDL_Surface *surface, const SDL_Rect &rect, int radius,
                                 uint32_t outer, uint32_t middle, uint32_t fill)
{
    if (rect.w <= 0 || rect.h <= 0) return;

    SDL_Surface *tmp = SDL_CreateRGBSurfaceWithFormat(0, rect.w, rect.h,
                                                      32, SDL_PIXELFORMAT_ARGB8888);
    if (!tmp) return;

    SDL_SetSurfaceBlendMode(tmp, SDL_BLENDMODE_BLEND);
    SDL_FillRect(tmp, nullptr, SDL_MapRGBA(tmp->format, 0, 0, 0, 0));
    SDL_Rect r0 = {0, 0, rect.w, rect.h};
    NEO_round_fill(tmp, r0, radius, outer);
    if (rect.w > 2 && rect.h > 2)
    {
        SDL_Rect r1 = {1, 1, rect.w - 2, rect.h - 2};
        NEO_round_fill(tmp, r1, std::max(0, radius - 1), middle);
    }
    if (rect.w > 4 && rect.h > 4)
    {
        SDL_Rect r2 = {2, 2, rect.w - 4, rect.h - 4};
        NEO_round_fill(tmp, r2, std::max(0, radius - 2), fill);
    }

    SDL_Rect dst = rect;
    SDL_BlitSurface(tmp, nullptr, surface, &dst);
    SDL_FreeSurface(tmp);
}

static void drawGradientCapsule(SDL_Surface *surface, const SDL_Rect &bar,
                                 int r, int g, int b, int a, int channel)
{
    if (bar.w <= 0 || bar.h <= 0) return;
    const int R = bar.h / 2;

    // Build the gradient into an ARGB temp surface, then alpha-blit it onto dst.
    SDL_Surface *grad = SDL_CreateRGBSurfaceWithFormat(0, bar.w, bar.h,
                                                       32, SDL_PIXELFORMAT_ARGB8888);
    if (!grad) return;
    SDL_SetSurfaceBlendMode(grad, SDL_BLENDMODE_BLEND);
    SDL_FillRect(grad, nullptr, SDL_MapRGBA(grad->format, 0, 0, 0, 0));

    for (int x = 0; x < bar.w; x++)
    {
        int ch_val = (bar.w > 1) ? (int)((float)x / (bar.w - 1) * 255.0f) : 128;
        uint8_t cr = (channel == 0) ? (uint8_t)ch_val : (uint8_t)r;
        uint8_t cg = (channel == 1) ? (uint8_t)ch_val : (uint8_t)g;
        uint8_t cb = (channel == 2) ? (uint8_t)ch_val : (uint8_t)b;
        uint8_t ca = (channel == 3) ? (uint8_t)ch_val : (uint8_t)a;
        uint32_t col = SDL_MapRGBA(grad->format, cr, cg, cb, ca);

        int y_inset = 0;
        if (R > 0) {
            if (x < R) {
                int dx = R - x;
                float dy = sqrtf((float)(R * R - dx * dx));
                y_inset = R - (int)dy;
            } else if (x >= bar.w - R) {
                int dx = x - (bar.w - 1 - R);
                float inner = (float)(R * R - dx * dx);
                if (inner < 0.0f) continue;
                y_inset = R - (int)sqrtf(inner);
            }
        }

        int col_h = bar.h - 2 * y_inset;
        if (col_h <= 0) continue;
        SDL_Rect col_rect = {x, y_inset, 1, col_h};
        SDL_FillRect(grad, &col_rect, col);
    }

    SDL_Rect dst = bar;
    SDL_BlitSurface(grad, nullptr, surface, &dst);
    SDL_FreeSurface(grad);
}

void ColorPickerMenu::drawSlider(SDL_Surface *surface, const SDL_Rect &row,
                                 const char *label, int value, bool is_selected, int channel)
{
    if (is_selected)
        NEO_card(surface, row, NEO_color(NEO_ROLE_SELECT),
            NEO_border_width(), NEO_shadow_offset());

    uint32_t text_color = NEO_color(is_selected ? NEO_ACCENT_INK : NEO_ROLE_TEXT);
    int pad = SCALE1(8);
    TTF_Font* label_font = font.label;
    int font_h = TTF_FontHeight(label_font);

    int label_w = 0;
    const char* labels[] = {"R", "G", "B", "A"};
    for (const char* l : labels)
        label_w = std::max(label_w, NEO_text_width(label_font, l));
    int label_x = row.x + pad + (label_w - NEO_text_width(label_font, label)) / 2;
    NEO_text(surface, label_font, label, label_x, row.y + (row.h - font_h) / 2,
        NEO_text_width(label_font, label), text_color, -1);

    char hex_str[4];
    snprintf(hex_str, sizeof(hex_str), "%02X", value);
    int hex_w = NEO_text_width(label_font, "00");
    NEO_text(surface, label_font, hex_str, row.x + row.w - pad - hex_w,
        row.y + (row.h - font_h) / 2, hex_w, text_color, 1);

    int bar_x = row.x + pad + label_w + pad;
    int bar_w = row.w - (bar_x - row.x) - pad - hex_w - pad;
    int bar_h = SCALE1(12);
    int bar_y = row.y + (row.h - bar_h) / 2;

    if (bar_w > SCALE1(10))
    {
        int border = MAX(2, SCALE1(1));
        NEO_round_card_flat(surface, {bar_x, bar_y, bar_w, bar_h},
            NEO_color(NEO_MUTED), border, NEO_RADIUS_SM);
        int inset = border + SCALE1(1);
        if (bar_w > inset * 2 && bar_h > inset * 2)
            drawGradientCapsule(surface,
                {bar_x + inset, bar_y + inset, bar_w - inset * 2, bar_h - inset * 2},
                r, g, b, a, channel);

        int circ_d = bar_h + SCALE1(2);
        int cx = bar_x + (int)((float)value / 255.0f * (bar_w - 1));
        cx = std::max(bar_x + circ_d / 2, std::min(bar_x + bar_w - 1 - circ_d / 2, cx));
        int cy = bar_y + bar_h / 2;
        NEO_round_fill(surface, {cx - circ_d / 2, cy - circ_d / 2, circ_d, circ_d},
            circ_d / 2, NEO_color(NEO_INK));
        int inner_d = circ_d - border * 2;
        if (inner_d > 0)
            NEO_round_fill(surface, {cx - inner_d / 2, cy - inner_d / 2, inner_d, inner_d},
                inner_d / 2, NEO_color(NEO_PAPER));
    }
}

void ColorPickerMenu::drawPreset(SDL_Surface *surface, const SDL_Rect &row,
                                 const ColorPreset &preset, bool is_selected)
{
    if (is_selected)
        NEO_card(surface, row, NEO_color(NEO_ROLE_SELECT),
            NEO_border_width(), NEO_shadow_offset());

    uint32_t text_color = NEO_color(is_selected ? NEO_ACCENT_INK : NEO_ROLE_TEXT);
    int pad = SCALE1(8);
    int sq = SCALE1(10);
    SDL_Rect sq_rect = {row.x + pad, row.y + (row.h - sq) / 2, sq, sq};
    NEO_round_card_flat(surface, sq_rect, preset.color, MAX(2, SCALE1(1)), SCALE1(1));

    char hex_str[16];
    snprintf(hex_str, sizeof(hex_str), "#%08X", preset.color);
    int label_h = TTF_FontHeight(font.label);
    int text_y = row.y + (row.h - label_h) / 2;
    int hex_w = NEO_text_width(font.label, hex_str);
    int hex_x = sq_rect.x + sq + SCALE1(4);
    NEO_text(surface, font.label, hex_str, hex_x, text_y, hex_w, text_color, -1);

    int name_x = hex_x + hex_w + SCALE1(6);
    int name_w = row.x + row.w - pad - name_x;
    if (name_w > SCALE1(10))
    {
        char fitted[128];
        NEO_fit_text(font.neo, preset.label.c_str(), fitted, sizeof(fitted), name_w);
        NEO_text(surface, font.neo, fitted, name_x,
            row.y + (row.h - TTF_FontHeight(font.neo)) / 2,
            name_w, text_color, -1);
    }
}

void ColorPickerMenu::drawCustom(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    char *primary_hints[] = {(char *)"B", (char *)"BACK", (char *)"A", (char *)"APPLY", nullptr};
    NEO_blitButtonGroup(primary_hints, 0, surface, 1);
    if (nav.selected < NUM_SLIDERS)
    {
        char *secondary_hints[] = {(char *)"L/R", (char *)"FINE", (char *)"L1/R1", (char *)"COARSE", nullptr};
        NEO_blitButtonGroup(secondary_hints, 0, surface, 0);
    }
    else
    {
        char *secondary_hints[] = {(char *)"X", (char *)"COPY", nullptr};
        NEO_blitButtonGroup(secondary_hints, 0, surface, 0);
    }

    const int TOP_OFFSET = SCALE1(4);
    const int PREVIEW_SIZE = SCALE1(BUTTON_SIZE * 2 + PADDING);
    const int SLIDER_AREA_W = dst.w - PREVIEW_SIZE - SCALE1(PADDING);
    const int row_h = NEO_ROW_H;

    uint32_t current = ((uint32_t)r << 24) | ((uint32_t)g << 16) |
                       ((uint32_t)b << 8) | (uint32_t)a;
    const char *channel_labels[] = {"R", "G", "B", "A"};
    int channel_values[] = {r, g, b, a};
    int bump_x = 0, bump_y = 0;
    NEO_List_offset(&nav, &bump_x, &bump_y);
    for (int i = 0; i < NUM_SLIDERS; i++)
    {
        SDL_Rect row = {dst.x, dst.y + TOP_OFFSET + i * row_h, SLIDER_AREA_W, row_h};
        if (nav.selected == i)
        {
            row.x += bump_x;
            row.y += bump_y;
        }
        drawSlider(surface, row, channel_labels[i], channel_values[i], nav.selected == i, i);
    }

    SDL_Rect preview = {
        dst.x + SLIDER_AREA_W + SCALE1(PADDING),
        dst.y + TOP_OFFSET + (NUM_SLIDERS * row_h - PREVIEW_SIZE) / 2,
        PREVIEW_SIZE,
        PREVIEW_SIZE
    };
    drawRoundedAlphaRect(surface, preview, NEO_RADIUS,
        NEO_color(NEO_INK), NEO_color(NEO_PAPER), current);

    int preset_top = dst.y + TOP_OFFSET + NUM_SLIDERS * row_h;
    for (int i = 0; i < (int)presets.size(); i++)
    {
        SDL_Rect row = {dst.x, preset_top + i * row_h, dst.w, row_h};
        if (row.y + row.h > dst.y + dst.h) break;
        bool is_selected = nav.selected == NUM_SLIDERS + i;
        if (is_selected)
        {
            row.x += bump_x;
            row.y += bump_y;
        }
        drawPreset(surface, row, presets[i], is_selected);
    }
}

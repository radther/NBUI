#include "menu.hpp"
extern "C" {
#include "neo.h"
}

extern "C"
{
#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
}

#include <cmath>
#include <mutex>
#include <shared_mutex>
typedef std::shared_mutex Lock;
typedef std::unique_lock< Lock >  WriteLock;
typedef std::shared_lock< Lock >  ReadLock;

static std::string overlayMessage;
static bool overlayVisible = false;
static OverlayDismissMode overlayDismissMode = OverlayDismissMode::None;
static int overlayProgress = -1; // -1 = no progress bar, otherwise 0..100
static SDL_Surface* overlaySurface = nullptr;
static SDL_Surface* overlayBackdrop = nullptr;
static Lock overlayLock;

static void drawOverlayLocal(SDL_Surface* screen);


///////////////////////////////////////////////////////////

MenuItem::MenuItem(ListItemType type, const std::string &name, const std::string &desc,
                   const std::vector<std::any> &values, const std::vector<std::string> &labels,
                   ValueGetCallback on_get, ValueSetCallback on_set, ValueResetCallback on_reset, 
                   MenuListCallback on_confirm, MenuList *submenu)
    : AbstractMenuItem(type, name, desc, on_get, on_set, on_reset, on_confirm, submenu), 
    values(values), labels(labels)
{
    initSelection();
}

MenuItem::MenuItem(ListItemType type, const std::string &name, const std::string &desc, const std::vector<std::any> &values,
                   ValueGetCallback on_get, ValueSetCallback on_set, ValueResetCallback on_reset,
                   MenuListCallback on_confirm, MenuList *submenu)
    : AbstractMenuItem(type, name, desc, on_get, on_set, on_reset, on_confirm, submenu), 
    values(values) /*labels({}),*/
{
    generateDefaultLabels();
    initSelection();
}

MenuItem::MenuItem(ListItemType type, const std::string &name, const std::string &desc, 
                   int min, int max, const std::string suffix,
                   ValueGetCallback on_get, ValueSetCallback on_set, ValueResetCallback on_reset,
                   MenuListCallback on_confirm, MenuList *submenu)
    : AbstractMenuItem(type, name, desc, on_get, on_set, on_reset, on_confirm, submenu)
{
    const int step = 1; // until we need it
    const int num = (max - min) / step + 1;
    for (int i = 0; i < num; i++)
        values.push_back(min + i * step);

    generateDefaultLabels(suffix);
    initSelection();
    assert(valueIdx >= 0);
}

MenuItem::MenuItem(ListItemType type, const std::string &name, const std::string &desc,
    MenuListCallback on_confirm, MenuList *submenu)
    : MenuItem(type, name, desc, 0,0, "", nullptr, nullptr, nullptr, on_confirm, submenu)
{}

void MenuItem::generateDefaultLabels(const std::string& suffix)
{
    labels.clear();
    for (auto v : values)
    {
        if (v.type() == typeid(std::string))
            labels.push_back(std::any_cast<std::string>(v) + suffix);
        else if (v.type() == typeid(float))
            labels.push_back(std::to_string(std::any_cast<float>(v)) + suffix);
        else if (v.type() == typeid(int))
            labels.push_back(std::to_string(std::any_cast<int>(v)) + suffix);
        else if (v.type() == typeid(uint32_t))
            labels.push_back(std::to_string(std::any_cast<uint32_t>(v)) + suffix);
        else if (v.type() == typeid(bool))
            labels.push_back((std::any_cast<bool>(v) ? "On" : "Off") + suffix);
        else
            assert(false); // needs more string conversion
    }
}

void MenuItem::initSelection()
{
    int oldValueIdx = valueIdx;
    valueIdx = -1;
    if (!values.empty())
    {
        valueIdx = 0;
        if (on_get)
        {
            // we know we can convert both std::any values to the same type
            const auto initialVal = on_get();
            try
            {
                for (int i = 0; i < values.size(); i++)
                {
                    const auto &v = values[i];
                    if (v.type() != initialVal.type())
                        LOG_error("type mismatch: %s vs. %s", v.type().name(), initialVal.type().name());

                    assert(v.type() == initialVal.type());

                    if (v.type() == typeid(float))
                    {
                        if (std::any_cast<float>(initialVal) == std::any_cast<float>(v))
                        {
                            valueIdx = i;
                            break;
                        }
                    }
                    else if (v.type() == typeid(int))
                    {
                        if (std::any_cast<int>(initialVal) == std::any_cast<int>(v))
                        {
                            valueIdx = i;
                            break;
                        }
                    }
                    else if (v.type() == typeid(unsigned int))
                    {
                        if (std::any_cast<unsigned int>(initialVal) == std::any_cast<unsigned int>(v))
                        {
                            valueIdx = i;
                            break;
                        }
                    }
                    else if (v.type() == typeid(uint32_t))
                    {
                        if (std::any_cast<uint32_t>(initialVal) == std::any_cast<uint32_t>(v))
                        {
                            valueIdx = i;
                            break;
                        }
                    }
                    else if (v.type() == typeid(bool))
                    {
                        if (std::any_cast<bool>(initialVal) == std::any_cast<bool>(v))
                        {
                            valueIdx = i;
                            break;
                        }
                    }
                    else if (v.type() == typeid(std::string))
                    {
                        if (std::any_cast<std::string>(initialVal) == std::any_cast<std::string>(v))
                        {
                            //LOG_info("Found equal strings %s and %s\n", initialVal, v);
                            valueIdx = i;
                            break;
                        }
                    }
                    else if (v.type() == typeid(std::basic_string<char>))
                    {
                        if (std::any_cast<std::basic_string<char>>(initialVal) == std::any_cast<std::basic_string<char>>(v))
                        {
                            //LOG_info("Found equal basic strings %s and %s\n", initialVal, v);
                            valueIdx = i;
                            break;
                        }
                    }
                    else
                    {
                        LOG_warn("Cant initialize selection for %s from unknown type %s\n", this->getLabel(), v.type().name());
                        // assert(false);
                    }
                }
            }
            catch (...)
            {
                // bad any cast
                LOG_warn("Bad any cast for %s\n", this->getLabel());
            }
            // this sadly doesnt work with std::any
            // auto it = std::find(values.cbegin(), values.cend(), on_get());
            // if (it == std::end(values))
            //    valueIdx = -1;
            // else
            //    valueIdx = std::distance(values.cbegin(), it);
        }
        assert(valueIdx >= 0);
    }
}

InputReactionHint MenuItem::handleInput(int &dirty)
{
    InputReactionHint hint = Unhandled;

    if (deferred)
    {
        assert(submenu);
        int subMenuJustClosed = 0;
        hint = submenu->handleInput(dirty, subMenuJustClosed);
        if (subMenuJustClosed) {
            defer(false);
            dirty = 1;
        }
        return hint;
    }

    // handle our custom behavior and return true if the input was handled
    if (PAD_justRepeated(BTN_LEFT))
    {
        hint = NoOp;
        if (prevValue())
        {
            if (on_set)
                on_set(getValue());
            dirty = 1;
        }
    }
    else if (PAD_justRepeated(BTN_RIGHT))
    {
        hint = NoOp;
        if (nextValue())
        {
            if (on_set)
                on_set(getValue());
            dirty = 1;
        }
    }
    if (PAD_justRepeated(BTN_L1))
    {
        hint = NoOp;
        if (prev(10))
        {
            if (on_set)
                on_set(getValue());
            dirty = 1;
        }
    }
    else if (PAD_justRepeated(BTN_R1))
    {
        hint = NoOp;
        if (next(10))
        {
            if (on_set)
                on_set(getValue());
            dirty = 1;
        }
    }
    else if (PAD_justPressed(BTN_A))
    {
        hint = NoOp; // not really, should check on_confirm
        if (on_confirm)
            hint = on_confirm(*this);
        dirty = 1;
    }

    return hint;
}

bool MenuItem::next(int n)
{
    if (valueIdx < 0)
        return false;
    valueIdx = (valueIdx + n) % values.size();
    return true;
}

bool MenuItem::prev(int n)
{
    if (valueIdx < 0)
        return false;
    valueIdx = (valueIdx + values.size() - n) % values.size();
    return true;
}

///////////////////////////////////////////////////////////

InputReactionHint TextInputMenuItem::handleInput(int &dirty) {
    // Handle deferred state - route input to keyboard submenu
    if (deferred) {
        assert(submenu);
        int subMenuJustClosed = 0;
        auto hint = submenu->handleInput(dirty, subMenuJustClosed);
        if (subMenuJustClosed) {
            defer(false);
            dirty = 1;
            // Don't propagate Exit up - just stay on current menu
            return NoOp;
        }
        return hint;
    }

    // Open keyboard when A is pressed
    if (PAD_justPressed(BTN_A)) {
        if (on_confirm) {
            auto hint = on_confirm(*this);
            dirty = 1;
            return hint;
        }
    }
    return Unhandled;
}

///////////////////////////////////////////////////////////

MenuList::MenuList(MenuItemType type, const std::string &descp, std::vector<AbstractMenuItem*> items, MenuListCallback on_change, MenuListCallback on_confirm)
    : type(type), desc(descp), items(items), on_change(on_change), on_confirm(on_confirm)
{
    // best effort layout based on the platform defines, user should really call performLayout manually
    performLayout((SDL_Rect){0, 0, FIXED_WIDTH, FIXED_HEIGHT});
    layout_called = false;
}

MenuList::~MenuList()
{
    WriteLock w(itemLock);
    for (auto item : items)
        delete item;
    items.clear();
}

static int neo_menu_desc_reserve()
{
    int line_h = font.label ? TTF_FontHeight(font.label) : SCALE1(7);
    return line_h * 2 + NEO_border_width() * 2 + NEO_shadow_offset();
}

void MenuList::clampScope()
{
    int rows = std::max(1, scope.max_visible_options);
    if (scope.count <= 0) {
        scope.start = 0;
        scope.end = 0;
        scope.selected = 0;
        scope.visible_rows = 0;
        return;
    }
    if (scope.selected >= scope.count) scope.selected = scope.count - 1;
    if (scope.selected < 0) scope.selected = 0;
    scope.start = NEO_list_scroll_start(scope.selected, scope.start, scope.count, rows);
    scope.end = std::min(scope.count, scope.start + rows);
    scope.visible_rows = std::min(scope.count, rows);
}

void MenuList::fitVisibleRows(int height)
{
    int rows = (height - neo_menu_desc_reserve()) / NEO_ROW_H;
    if (rows < 1) rows = 1;
    if (rows == scope.max_visible_options) return;
    scope.max_visible_options = rows;
    clampScope();
}

void MenuList::performLayout(const SDL_Rect &dst)
{
    ReadLock r(itemLock);
    // TODO: consecutive calls to this should only update max_visible rows
    // and try to persist the current selection state
    // TODO: If we ever need to add menu entries dynamically, this potentially
    // needs to be called again after.
    scope.start = 0;
    scope.selected = 0;
    scope.count = items.size();
    scope.max_visible_options = (dst.h - neo_menu_desc_reserve()) / NEO_ROW_H;
    if (scope.max_visible_options < 1)
        scope.max_visible_options = 1;
    clampScope();

    for (auto itm : items)
        if (itm->getSubMenu())
            itm->getSubMenu()->performLayout(dst);

    layout_called = true;
}

bool MenuList::selectNext()
{
    if (scope.count <= 0)
        return true;
    NEO_list_move_selection(&scope.selected, scope.count, 1, 1);
    clampScope();
    return true;
}

bool MenuList::selectPrev()
{
    if (scope.count <= 0)
        return true;
    NEO_list_move_selection(&scope.selected, scope.count, -1, 1);
    clampScope();
    return true;
}

std::string MenuList::getSelectedItemName() const
{
    if(items.empty())
        return "";

    int selected_row = scope.selected - scope.start;
    return items.at(selected_row)->getName();
}

std::string MenuList::getActiveTitle() const
{
    if (items.empty()) return desc;
    auto cur = items.at(scope.selected);
    if (cur && cur->isDeferred() && cur->getSubMenu())
        return cur->getSubMenu()->getActiveTitle();
    return desc;
}

bool MenuList::usesCustomHints() const
{
    if (type == MenuItemType::Custom)
        return true;
    if (items.empty())
        return false;
    auto cur = items.at(scope.selected);
    if (cur && cur->isDeferred() && cur->getSubMenu())
        return cur->getSubMenu()->usesCustomHints();
    return false;
}

bool MenuList::selectByName(const std::string &name)
{
    if(name.empty())
        return false;

    int toSelect = -1;
    for (int i = 0; i < items.size() && toSelect < 0; i++)
        if(items.at(i)->getName() == name)
            toSelect = i;
    //LOG_info("Found element %s (%d) at pos %d\n", name.c_str(), scope.selected - scope.start, toSelect);
    if (toSelect >= 0)
    {
        performLayout((SDL_Rect){0, 0, FIXED_WIDTH, FIXED_HEIGHT});
        scope.selected = toSelect;
        clampScope();
        return true;
    }
    return false;
}

// returns true if the input was handled
InputReactionHint MenuList::handleInput(int &dirty, int &quit)
{
    bool tryDismiss = false;
    {
        ReadLock r(overlayLock);
        if (overlayVisible) {
             bool dismissed = false;
             if (overlayDismissMode == OverlayDismissMode::DismissOnA && PAD_justPressed(BTN_A)) dismissed = true;
             else if (overlayDismissMode == OverlayDismissMode::DismissOnB && PAD_justPressed(BTN_B)) dismissed = true;

             if (dismissed) {
                 tryDismiss = true;
             } else {
                 return NoOp;
             }
        }
    }

    if (tryDismiss) {
        hideOverlay();
        dirty = 1;
        return NoOp;
    }

    ReadLock r(itemLock);
    AbstractMenuItem *cur = items.at(scope.selected);
    InputReactionHint handled = cur->handleInput(dirty);
    // Left/right (and L1/R1) adjust the current row without moving the
    // cursor. Shake that row horizontally on every press/repeat. Deferred
    // submenus handle their own shake when they recurse above.
    if (!cur->isDeferred())
    {
        int dir = 0;
        if (PAD_justRepeated(BTN_LEFT) || PAD_justRepeated(BTN_L1)) dir = -1;
        else if (PAD_justRepeated(BTN_RIGHT) || PAD_justRepeated(BTN_R1)) dir = 1;
        if (dir != 0 && startBump(dir, 0))
            dirty = 1;
    }
    if(handled == ResetAllItems) {
        resetAllItems();
        dirty = 1;
        return NoOp;
    }
    else if (handled == Exit) {
        quit = 1;
        return NoOp;
    }
    else if (handled != Unhandled)
        return handled;

    if (PAD_justRepeated(BTN_UP))
    {
        if (scope.selected == 0 && !PAD_justPressed(BTN_UP))
            return NoOp; // stop at top
        if (selectPrev())
            dirty = 1;
        return NoOp;
    }
    else if (PAD_justRepeated(BTN_DOWN))
    {
        if (scope.selected == scope.count - 1 && !PAD_justPressed(BTN_DOWN))
            return NoOp; // stop at bottom
        if (selectNext())
            dirty = 1;
        return NoOp;
    }
    else if (on_change)
    {
        // do we even need this?
    }
    else if (on_confirm && PAD_justPressed(BTN_A))
    {
        // do we even need this?
    }
    else if (PAD_justPressed(BTN_B))
    {
        quit = 1;
        return NoOp;
    }

    return Unhandled;
}

void MenuList::draw(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    assert(layout_called);
    fitVisibleRows(dst.h);
    ReadLock r(itemLock);

    auto cur = !items.empty() ? items.at(scope.selected) : nullptr;
    if (cur && cur->isDeferred())
    {
        assert(cur->getSubMenu());
        cur->getSubMenu()->draw(surface, dst, dstTitle);
    }
    else
    {
        if (type == MenuItemType::Custom)
        {
            drawCustom(surface, dst, dstTitle);
            return;
        }

        drawRows(surface, dst);

        if (cur && !cur->getDesc().empty())
        {
            int border = NEO_border_width();
            int shadow = NEO_shadow_offset();
            int line_h = font.label ? TTF_FontHeight(font.label) : SCALE1(7);
            int box_h = line_h * 2 + border * 2;
            SDL_Rect box = {dst.x, dst.y + dst.h - shadow - box_h, dst.w, box_h};
            NEO_card(surface, box, NEO_color(NEO_ROLE_SURFACE), border, shadow);

            int pad_x = border + SCALE1(6);
            int inner_w = box.w - pad_x * 2;
            if (inner_w < 1) inner_w = 1;
            char wrapped[1024];
            int lines = NEO_wrap_text_block(font.label, cur->getDesc().c_str(),
                wrapped, sizeof(wrapped), inner_w);
            if (lines > 2)
            {
                int seen = 0;
                for (char* p = wrapped; *p; p++)
                {
                    if (*p == '\n' && ++seen >= 2)
                    {
                        *p = '\0';
                        break;
                    }
                }
            }
            if (wrapped[0])
            {
                int inner_h = box.h - border * 2;
                int th = NEO_wrapped_text_height(font.label, wrapped, 0);
                int ty = box.y + border + std::max(0, (inner_h - th) / 2);
                NEO_text_wrapped(surface, font.label, wrapped, box.x + pad_x, ty,
                    inner_w, NEO_color(NEO_ROLE_SUBTEXT), 0, 0);
            }
        }
    }

    {
        WriteLock w(overlayLock);
        overlaySurface = surface;
    }

    drawOverlayLocal(surface);
}

bool MenuList::startBump(int dir, int axis)
{
    if (!CFG_getMenuAnimations() || dir == 0)
    {
        NEO_shake_start(&bump, 0, 0);
        return false;
    }
    NEO_shake_start_axis(&bump, dir, axis, 1);
    return true;
}

void MenuList::prepareSelectionAnim(int selected_row, int visible)
{
    if (anim_last_selected < 0)
    {
        anim_last_selected = scope.selected;
        anim_last_start = scope.start;
        return;
    }
    if (scope.selected != anim_last_selected || scope.start != anim_last_start)
    {
        int prev_row = anim_last_selected - anim_last_start;
        if (prev_row < 0 || prev_row >= visible)
            prev_row = selected_row;
        int dir = 0;
        if (selected_row > prev_row) dir = 1;
        else if (selected_row < prev_row) dir = -1;
        else if (scope.start > anim_last_start) dir = 1;
        else if (scope.start < anim_last_start) dir = -1;
        if (dir != 0)
            startBump(dir, 1);
        anim_last_selected = scope.selected;
        anim_last_start = scope.start;
    }
}

float MenuList::selectionAnimRow(int selected_row)
{
    return (float)selected_row;
}

void MenuList::selectionBumpOffset(int &dx, int &dy)
{
    NEO_shake_offset_xy(&bump, &dx, &dy);
}

void MenuList::drawRows(SDL_Surface *surface, const SDL_Rect &dst)
{
    if (items.empty())
    {
        NEO_message(surface, "Empty folder", dst);
        return;
    }

    int row_w = dst.w;
    if (row_w < 1) row_w = 1;
    int selected_row = scope.selected - scope.start;
    int visible = scope.end - scope.start;
    prepareSelectionAnim(selected_row, visible);

    for (int i = scope.start, j = 0; i < scope.end; i++, j++)
    {
        if (j == selected_row)
            continue;
        SDL_Rect row = {dst.x, dst.y + j * NEO_ROW_H, row_w, NEO_ROW_H};
        drawRowItem(surface, row, *items[i], false);
    }

    if (selected_row >= 0 && selected_row < visible)
    {
        int bump_x = 0, bump_y = 0;
        selectionBumpOffset(bump_x, bump_y);
        SDL_Rect row = {
            dst.x + bump_x,
            dst.y + selected_row * NEO_ROW_H + bump_y,
            row_w,
            NEO_ROW_H
        };
        drawRowItem(surface, row, *items[scope.selected], true);
    }
}

void MenuList::drawRowItem(SDL_Surface *surface, const SDL_Rect &dst, const AbstractMenuItem &item, bool selected)
{
    int state = selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL;
    const char* name = item.getName().c_str();

    if (item.getType() == ListItemType::Custom)
    {
        item.drawCustomItem(surface, dst, item, selected);
        return;
    }

    if (item.getType() == ListItemType::Color && item.hasValue())
    {
        uint32_t rawColor = item.on_get
            ? std::any_cast<uint32_t>(item.on_get())
            : std::any_cast<uint32_t>(item.getValue());
        char hexLabel[16];
        snprintf(hexLabel, sizeof(hexLabel), "0x%08X", rawColor);
        NEO_list_row_color(surface, dst, name, hexLabel, rawColor, state);
        return;
    }

    const char* meta = nullptr;
    std::string label;
    if (item.getType() != ListItemType::Button && item.hasValue())
    {
        label = item.getLabel();
        if (!label.empty())
            meta = label.c_str();
    }
    NEO_list_row(surface, dst, name, meta, state);
}

void MenuList::resetAllItems()
{
    ReadLock r(itemLock);
    for(auto item : items) {
        if(item->on_reset) {
            item->on_reset();
            item->initSelection();
 
        }
    }
}

bool MenuList::animating() const
{
    if (NEO_shake_active(&bump))
        return true;
    if (!items.empty())
    {
        auto cur = items.at(scope.selected);
        if (cur && cur->isDeferred() && cur->getSubMenu())
            return cur->getSubMenu()->animating();
    }
    return false;
}

static void presentOverlay(const std::string& message, OverlayDismissMode dismissMode, int progress)
{
    bool wasVisible = false;
    {
        WriteLock w(overlayLock);
        wasVisible = overlayVisible;
        overlayMessage = message;
        overlayVisible = true;
        overlayDismissMode = dismissMode;
        overlayProgress = progress;
    }

    // We want to force a draw right now since usually we are about to block.
    // Keep a snapshot of the UI so repeated progress updates redraw the menu
    // behind the modal instead of leaving the previous overlay text behind.
    WriteLock w(overlayLock);
    if (overlaySurface) {
        bool needsBackdrop = !wasVisible || !overlayBackdrop ||
                             overlayBackdrop->w != overlaySurface->w ||
                             overlayBackdrop->h != overlaySurface->h;
        if (needsBackdrop) {
            if (overlayBackdrop) SDL_FreeSurface(overlayBackdrop);
            overlayBackdrop = SDL_ConvertSurface(overlaySurface, overlaySurface->format, 0);
        }
        if (overlayBackdrop)
            SDL_BlitSurface(overlayBackdrop, NULL, overlaySurface, NULL);
        else
            SDL_FillRect(overlaySurface, NULL, SDL_MapRGB(overlaySurface->format, 0, 0, 0));
        drawOverlayLocal(overlaySurface);
        GFX_flip(overlaySurface);
    }
}

void MenuList::showOverlay(const std::string& message, OverlayDismissMode dismissMode)
{
    presentOverlay(message, dismissMode, -1);
}

void MenuList::showProgressOverlay(const std::string& message, int progress, OverlayDismissMode dismissMode)
{
    if (progress < 0) progress = -1;
    if (progress > 100) progress = 100;
    presentOverlay(message, dismissMode, progress);
}

void MenuList::hideOverlay()
{
    WriteLock w(overlayLock);
    overlayVisible = false;
    if (overlayBackdrop) {
        SDL_FreeSurface(overlayBackdrop);
        overlayBackdrop = nullptr;
    }
}

bool MenuList::isOverlayVisible()
{
    ReadLock r(overlayLock);
    return overlayVisible;
}


static void drawOverlayLocal(SDL_Surface* screen) {
    // ReadLock r(overlayLock); // Assumes caller held lock or is safe
    if (!overlayVisible) return;

    if (!screen) return;

    NEO_scrim(screen);

    const int pad = SCALE1(PADDING);
    const int textPad = SCALE1(18);
    const int cardW = MIN(screen->w - pad * 2, SCALE1(520));
    const int textW = cardW - textPad * 2;
    const int lineGap = SCALE1(2);
    TTF_Font* overlayFont = font.neoBold;

    std::vector<SDL_Surface*> lines;
    int textH = 0;
    size_t pos = 0;
    while (pos <= overlayMessage.size()) {
        size_t nl = overlayMessage.find('\n', pos);
        std::string para = overlayMessage.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? overlayMessage.size() + 1 : nl + 1;

        // A space keeps blank lines as real rows without special casing the layout.
        const char* text = para.empty() ? " " : para.c_str();
        SDL_Surface* line = TTF_RenderUTF8_Blended_Wrapped(overlayFont, text, NEO_sdl_color(NEO_INK), textW);
        if (!line) continue;
        lines.push_back(line);
        textH += line->h + lineGap;
    }

    const bool hasProgress = overlayProgress >= 0;
    const int barH = SCALE1(22);
    const int progressGap = hasProgress ? SCALE1(16) : 0;
    int cardH = textPad * 2 + textH + progressGap + (hasProgress ? barH : 0);
    const int maxH = screen->h - pad * 2;
    if (cardH > maxH) cardH = maxH;

    SDL_Rect card = {(screen->w - cardW) / 2, (screen->h - cardH) / 2, cardW, cardH};
    NEO_card(screen, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());

    int y = card.y + textPad;
    for (SDL_Surface* line : lines) {
        if (y + line->h > card.y + cardH - textPad) break;
        int x = card.x + (cardW - line->w) / 2;
        SDL_Rect lineRect = {x, y, line->w, line->h};
        SDL_BlitSurface(line, NULL, screen, &lineRect);
        y += line->h + lineGap;
    }
    for (SDL_Surface* line : lines) SDL_FreeSurface(line);

    if (hasProgress) {
        char pct[8];
        snprintf(pct, sizeof(pct), "%d%%", overlayProgress);
        // Reserve the width of the widest percentage so the progress bar
        // keeps a fixed length while the number changes.
        int pctW = NEO_text_width(overlayFont, "100%");
        int pctH = TTF_FontHeight(overlayFont);
        int barGap = SCALE1(12);
        int barW = textW - pctW - barGap - SCALE1(2);
        int barX = card.x + textPad;
        int barY = MIN(y + progressGap, card.y + cardH - textPad - barH);

        NEO_progress(screen, (SDL_Rect){barX, barY, barW, barH}, overlayProgress, NEO_color(NEO_YELLOW));

        NEO_text(screen, overlayFont, pct, barX + barW + barGap, barY + (barH - pctH) / 2, pctW, NEO_color(NEO_INK), 1);
    }

    if (overlayDismissMode == OverlayDismissMode::DismissOnB) {
        char* hints[] = {(char*)("B"), (char*)("BACK"), NULL};
        NEO_blitButtonGroup(hints, 1, screen, 1);
    } else if (overlayDismissMode == OverlayDismissMode::DismissOnA) {
        char* hints[] = {(char*)("A"), (char*)("OK"), NULL};
        NEO_blitButtonGroup(hints, 1, screen, 1);
    } else if (overlayDismissMode == OverlayDismissMode::CancelHint) {
        char* hints[] = {(char*)("B"), (char*)("CANCEL"), NULL};
        NEO_blitButtonGroup(hints, 1, screen, 1);
    } else if (overlayDismissMode == OverlayDismissMode::AcceptOrReturn) {
        char* hints[] = {(char*)("A"), (char*)("OKAY"), (char*)("B"), (char*)("BACK"), NULL};
        NEO_blitButtonGroup(hints, 1, screen, 1);
    }
}

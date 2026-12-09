#include "menu.hpp"
extern "C" {
#include "neo.h"
}

extern "C"
{
#include "defines.h"
#include "api.h"
#include "utils.h"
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
    if (type == MenuItemType::Main)
    {
        scope.max_visible_options = (dst.h - SCALE1(PILL_SIZE)) / SCALE1(PILL_SIZE);
    }
    else
    {
        // we are leaving some space to show the description label here, account for roughly two lines or one pill
        // also account for the scroll icon, in case we need it.
        // scope.max_visible_options = (dst.h - SCALE1(PILL_SIZE * 2)) / SCALE1(BUTTON_SIZE);
        scope.max_visible_options = (dst.h - SCALE1(PILL_SIZE)) / SCALE1(BUTTON_SIZE);
    }
    scope.end = std::min(scope.count, scope.max_visible_options);
    scope.visible_rows = scope.end;

    for (auto itm : items)
        if (itm->getSubMenu())
            itm->getSubMenu()->performLayout(dst);

    layout_called = true;
}

bool MenuList::selectNext()
{
    scope.selected++;
    if (scope.selected >= scope.count)
    {
        scope.selected = 0;
        scope.start = 0;
        scope.end = scope.visible_rows;
    }
    else if (scope.selected >= scope.end)
    {
        scope.start++;
        scope.end++;
    }

    return true;
}

bool MenuList::selectPrev()
{
    scope.selected--;
    if (scope.selected < 0)
    {
        scope.selected = scope.count - 1;
        scope.start = std::max(0, scope.count - scope.max_visible_options);
        scope.end = scope.count;
    }
    else if (scope.selected < scope.start)
    {
        scope.start--;
        scope.end--;
    }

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
        while(toSelect > 0) {
            selectNext();
            toSelect--;
        }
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
    InputReactionHint handled = items.at(scope.selected)->handleInput(dirty);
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

SDL_Rect MenuList::itemSizeHint(const AbstractMenuItem &item)
{
    if (type == MenuItemType::Fixed)
    {
        return {0, 0, 0, SCALE1(PILL_SIZE)};
    }
    else if (type == MenuItemType::List)
    {
        // calculate the size of the list
        int w = 0;
        TTF_SizeUTF8(font.neo, item.getName().c_str(), &w, NULL);
        w += SCALE1(OPTION_PADDING * 2);
        return {0, 0, w, SCALE1(PILL_SIZE)};
    }
    else if (type == MenuItemType::Input || type == MenuItemType::Var)
    {
        int w = 0;
        int lw = 0;
        int rw = 0;
        TTF_SizeUTF8(font.neo, item.getName().c_str(), &lw, NULL);
        // get the width of the widest row
        int mrw = 0;
        // every value list in an input table is the same
        // so only calculate rw for the first item...
        if (!mrw || type != MenuItemType::Input)
        {
            for (int j = 0; item.getValues().size() > j && !item.getLabels()[j].empty(); j++)
            {
                TTF_SizeUTF8(font.neoSmall, item.getLabels()[j].c_str(), &rw, NULL);
                if (lw + rw > w)
                    w = lw + rw;
                if (rw > mrw)
                    mrw = rw;
            }
        }
        else
        {
            w = lw + mrw;
        }
        w += SCALE1(OPTION_PADDING * 4);
        return {0, 0, w, SCALE1(PILL_SIZE)};
    }
    else if (type == MenuItemType::Main)
    {
        int w = 0;
        TTF_SizeUTF8(font.neoBold, item.getName().c_str(), &w, NULL);
        w += SCALE1(BUTTON_PADDING * 2);
        return {0, 0, w, SCALE1(PILL_SIZE)};
    }
    else
    {
        assert(false); // new enum value?
    }
}

void MenuList::draw(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    assert(layout_called);
    ReadLock r(itemLock);

    auto cur = !items.empty() ? items.at(scope.selected) : nullptr;
    if (cur && cur->isDeferred())
    {
        assert(cur->getSubMenu());
        cur->getSubMenu()->draw(surface, dst, dstTitle);
    }
    else
    {
        // iterate all items and draw them vertically
        switch (type)
        {
        case MenuItemType::List:
            drawList(surface, dst, dstTitle);
            break;
        case MenuItemType::Fixed:
            drawFixed(surface, dst, dstTitle);
            break;
        case MenuItemType::Var:
        case MenuItemType::Input:
            drawInput(surface, dst, dstTitle);
            break;
        case MenuItemType::Main:
            drawMain(surface, dst, dstTitle);
            break;
        case MenuItemType::Custom:
            drawCustom(surface, dst, dstTitle);
            return; // no further drawing over custom
        default:
            assert(false && "Unknown list type");
        }

        // Handle overflow (anything but Main and Custom)
        if (type != MenuItemType::Main && items.size() > scope.max_visible_options)
        {
            const int SCROLL_WIDTH = 24;
            const int SCROLL_HEIGHT = 6;
            SDL_Rect rect = dst;
            rect = dx(rect, (rect.w - SCALE1(SCROLL_WIDTH)) / 2);
            rect = dy(rect, SCALE1((-SCROLL_HEIGHT) / 2));
            rect.w = SCALE1(SCROLL_WIDTH);
            rect.h -= SCALE1(PILL_SIZE); // account for description space at the bottom

            if (scope.start > 0) {
                SDL_Rect up = {rect.x, rect.y - SCALE1(PADDING), rect.w, SCALE1(12)};
                NEO_badge(surface, font.label, up, "UP", NEO_color(NEO_YELLOW), NEO_color(NEO_ACCENT_INK), 2, 2);
            }
            if (scope.end < scope.count) {
                SDL_Rect down = {rect.x, rect.y + rect.h + SCALE1(SCROLL_HEIGHT) / 2, rect.w, SCALE1(12)};
                NEO_badge(surface, font.label, down, "DOWN", NEO_color(NEO_YELLOW), NEO_color(NEO_ACCENT_INK), 2, 2);
            }
        }

        if (cur && cur->getDesc().length() > 0)
        {
            int w, h;
            const auto description = cur->getDesc();
            GFX_sizeText(font.neoSmall, description.c_str(), SCALE1(FONT_SMALL), &w, &h);
            GFX_blitTextCPP(font.neoSmall, description.c_str(), SCALE1(FONT_SMALL), NEO_sdl_color(NEO_INK), surface, {(dst.x + dst.w - w) / 2, dst.y + dst.h - h, w, h});
        }
    }

    {
        WriteLock w(overlayLock);
        overlaySurface = surface;
    }

    drawOverlayLocal(surface);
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
        {
            bump_start = SDL_GetTicks();
            bump_dir = dir;
            bump_active = 1;
        }
        anim_last_selected = scope.selected;
        anim_last_start = scope.start;
    }
}

float MenuList::selectionAnimRow(int selected_row)
{
    return (float)selected_row;
}

int MenuList::selectionBumpOffset()
{
    if (!bump_active) return 0;
    float t = (float)(SDL_GetTicks() - bump_start) / 160.0f;
    if (t >= 1.0f)
    {
        t = 1.0f;
        bump_active = 0;
        return 0;
    }
    return bump_dir * (int)(SCALE1(4) * sinf(t * 3.14159265f));
}

void MenuList::drawList(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    // we ignore type here, it all paints the same.
    if (max_width == 0)
    {
        int mw = 0;
        for (auto item : items)
        {
            auto hintRect = itemSizeHint(*item);
            if (hintRect.w > mw)
                mw = hintRect.w;
        }
        // cache the result
        max_width = std::min(mw, dst.w);
    }

    SDL_Rect rect = dst;
    int row_h = SCALE1(BUTTON_SIZE);
    int selected_row = scope.selected - scope.start;
    int visible = scope.end - scope.start;
    prepareSelectionAnim(selected_row, visible);
    float anim_row = selectionAnimRow(selected_row);

    for (int i = scope.start, j = 0; i < scope.end; i++, j++)
    {
        if (j == selected_row)
            continue;
        auto pos = dy(rect, SCALE1(j * BUTTON_SIZE));
        pos.h = row_h;
        pos.w = dst.w;
        drawListItem(surface, pos, *items[i], false);
    }

    if (selected_row >= 0 && selected_row < visible)
    {
        SDL_Rect sel = {rect.x, rect.y + (int)(anim_row * row_h) + selectionBumpOffset(), rect.w, row_h};
        drawListItem(surface, sel, *items[scope.selected], true);
    }
}

void MenuList::drawListItem(SDL_Surface *surface, const SDL_Rect &dst, const AbstractMenuItem &item, bool selected)
{
    SDL_Color text_color = NEO_sdl_color(selected ? NEO_ACCENT_INK : NEO_INK);
    SDL_Surface *text;
    neoRow(surface, dst, selected, NEO_BLUE);
    text = TTF_RenderUTF8_Blended(font.neo, item.getName().c_str(), text_color);
    SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + SCALE1(OPTION_PADDING), dst.y  + ((dst.h - text->h) / 2)});
    SDL_FreeSurface(text);
}

void MenuList::drawFixed(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    // NOTE: no need to calculate max width
    int mw = dst.w;
    // int lw,rw;
    // lw = rw = mw / 2;
    max_width = mw; // not sure about this one

    SDL_Rect rect = dst;
    int row_h = SCALE1(BUTTON_SIZE);
    int selected_row = scope.selected - scope.start;
    int visible = scope.end - scope.start;
    prepareSelectionAnim(selected_row, visible);
    float anim_row = selectionAnimRow(selected_row);

    for (int i = scope.start, j = 0; i < scope.end; i++, j++)
    {
        if (j == selected_row)
            continue;
        auto pos = dy(rect, SCALE1(j * BUTTON_SIZE));
        pos.h = row_h;
        drawFixedItem(surface, pos, *items[i], false);
    }
    if (selected_row >= 0 && selected_row < visible)
    {
        SDL_Rect sel = {rect.x, rect.y + (int)(anim_row * row_h) + selectionBumpOffset(), rect.w, row_h};
        drawFixedItem(surface, sel, *items[scope.selected], true);
    }
}

void MenuList::drawFixedItem(SDL_Surface *surface, const SDL_Rect &dst, const AbstractMenuItem &item, bool selected)
{
    SDL_Color text_color = NEO_sdl_color(selected ? NEO_ACCENT_INK : NEO_INK);
    SDL_Color text_color_value = NEO_sdl_color(selected ? NEO_ACCENT_INK : NEO_INK);
    SDL_Surface *text;

    // hack - this should be correlated to max_width
    int mw = dst.w;
    neoRow(surface, dst, selected, NEO_ORANGE);

    if (item.getValue().has_value())
    {
        text = TTF_RenderUTF8_Blended(font.neoSmall, item.getLabel().c_str(), text_color_value);

        if (item.getType() == ListItemType::Color)
        {
            // Read the live color directly from on_get() so the swatch and hex
            // label always reflect the current value, even after the RGB picker
            // sets an arbitrary color that is not in the predefined palette.
            uint32_t rawColor = item.on_get
                ? std::any_cast<uint32_t>(item.on_get())
                : std::any_cast<uint32_t>(item.getValue());
            SDL_Rect rect = {
                dst.x + dst.w - SCALE1(OPTION_PADDING + FONT_TINY),
                dst.y + SCALE1(BUTTON_SIZE - FONT_TINY) / 2,
                SCALE1(FONT_TINY), SCALE1(FONT_TINY)};
            NEO_round_card_flat(surface, rect, rawColor, MAX(2, SCALE1(1)), SCALE1(1));
#define COLOR_PADDING 4
            // Rerender the label from the live hex value
            SDL_FreeSurface(text);
            char hexLabel[12];
            snprintf(hexLabel, sizeof(hexLabel), "0x%08X", rawColor);
            text = TTF_RenderUTF8_Blended(font.neoSmall, hexLabel, text_color_value);
            SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + mw - text->w - SCALE1(OPTION_PADDING + COLOR_PADDING + FONT_TINY), dst.y + ((dst.h - text->h) / 2)});
        }
        else if(item.getType() == ListItemType::Button) {
            // dont draw anything for now, could be a button hint later
        }
        else if(item.getType() == ListItemType::Custom) {
            item.drawCustomItem(surface, dst, item, selected);
            SDL_FreeSurface(text);
            return;
        }
        else // Generic and fallback
            SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + mw - text->w - SCALE1(OPTION_PADDING), dst.y + ((dst.h - text->h) / 2)});
        SDL_FreeSurface(text);
    }

    // TODO: blit a black pill on unselected rows (to cover longer item->values?) or truncate longer item->values?

    text = TTF_RenderUTF8_Blended(font.neo, item.getName().c_str(), text_color);
    SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + SCALE1(OPTION_PADDING), dst.y + ((dst.h - text->h) / 2)});
    SDL_FreeSurface(text);
}

void MenuList::drawInput(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    // TODO: handle type if we need it
    if (max_width == 0)
    {
        // get the width of the widest row
        int mw = 0;
        for (auto item : items)
        {
            auto hintRect = itemSizeHint(*item);
            if (hintRect.w > mw)
                mw = hintRect.w;
        }
        // cache the result
        max_width = std::min(mw, dst.w);
    }

    SDL_Rect rect = dst;
    rect = dx(rect, (rect.w - max_width) / 2);

    int row_h = SCALE1(BUTTON_SIZE);
    int selected_row = scope.selected - scope.start;
    int visible = scope.end - scope.start;
    prepareSelectionAnim(selected_row, visible);
    float anim_row = selectionAnimRow(selected_row);

    for (int i = scope.start, j = 0; i < scope.end; i++, j++)
    {
        if (j == selected_row)
            continue;
        auto pos = dy(rect, SCALE1(j * BUTTON_SIZE));
        pos.h = row_h;
        pos.w = max_width;
        drawInputItem(surface, pos, *items[i], false);
    }
    if (selected_row >= 0 && selected_row < visible)
    {
        SDL_Rect sel = {rect.x, rect.y + (int)(anim_row * row_h) + selectionBumpOffset(), max_width, row_h};
        drawInputItem(surface, sel, *items[scope.selected], true);
    }
}

void MenuList::drawInputItem(SDL_Surface *surface, const SDL_Rect &dst, const AbstractMenuItem &item, bool selected)
{
    SDL_Color text_color = NEO_sdl_color(selected ? NEO_ACCENT_INK : NEO_INK);
    SDL_Surface *text;
    int mw = dst.w;
    neoRow(surface, dst, selected, NEO_BLUE);
    text = TTF_RenderUTF8_Blended(font.neo, item.getName().c_str(), text_color);
    SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + SCALE1(OPTION_PADDING), dst.y + ((dst.h - text->h) / 2)});
    SDL_FreeSurface(text);

    if (/*await_input &&*/ selected)
    {
        // buh
    }
    else if (item.getValue().has_value())
    {
        text = TTF_RenderUTF8_Blended(font.neoSmall, item.getLabel().c_str(), NEO_sdl_color(selected ? NEO_ACCENT_INK : NEO_INK));
        SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + mw - text->w - SCALE1(OPTION_PADDING), dst.y + ((dst.h - text->h) / 2)});
        SDL_FreeSurface(text);
    }
}

void MenuList::drawMain(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    // we ignore type here, it all paints the same.
    // no size calc to do here, each line is as wide as needed.

    if (scope.count > 0)
    {
        int row_h = SCALE1(PILL_SIZE);
        int selected_row = scope.selected - scope.start;
        int visible = scope.end - scope.start;
        prepareSelectionAnim(selected_row, visible);
        float anim_row = selectionAnimRow(selected_row);

        for (int i = scope.start, j = 0; i < scope.end; i++, j++)
        {
            if (j == selected_row)
                continue;
            auto pos = dy(dst, SCALE1(j * PILL_SIZE));
            pos.h = row_h;
            drawMainItem(surface, pos, *items[i], false);
        }
        if (selected_row >= 0 && selected_row < visible)
        {
            SDL_Rect sel = {dst.x, dst.y + (int)(anim_row * row_h) + selectionBumpOffset(), dst.w, row_h};
            drawMainItem(surface, sel, *items[scope.selected], true);
        }
    }
    else
    {
        GFX_blitMessageCPP(font.neoBold, "Empty folder", surface, dst);
    }
}

void MenuList::drawMainItem(SDL_Surface *surface, const SDL_Rect &dst, const AbstractMenuItem &item, bool selected)
{
    SDL_Color text_color = NEO_sdl_color(selected ? NEO_ACCENT_INK : NEO_INK);
    SDL_Surface *text;

    // TODO: unique item handling (draws grey text)
    const bool unique = false;

    char truncated[256];
    int text_width = GFX_truncateText(font.neo, item.getName().c_str(), truncated, dst.w, SCALE1(BUTTON_PADDING * 2));
    int max_width = std::min(dst.w, text_width);
    neoRow(surface, dst, selected, NEO_YELLOW);
    text = TTF_RenderUTF8_Blended(font.neo, truncated, text_color);
    SDL_BlitSurfaceCPP(text, {}, surface, {dst.x + SCALE1(BUTTON_PADDING), dst.y + ((dst.h - text->h) / 2)});
    SDL_FreeSurface(text);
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
    return bump_active != 0;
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

    NEO_fill_alpha(screen, (SDL_Rect){0, 0, screen->w, screen->h}, 0x00000088);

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
    NEO_card(screen, card, NEO_color(NEO_PAPER), MAX(3, SCALE1(1)), MAX(5, SCALE1(2)));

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
        int pctW = NEO_text_width(overlayFont, pct);
        int pctH = TTF_FontHeight(overlayFont);
        int barGap = SCALE1(12);
        int barW = textW - pctW - barGap - SCALE1(2);
        int barX = card.x + textPad;
        int barY = MIN(y + progressGap, card.y + cardH - textPad - barH);

        NEO_card(screen, (SDL_Rect){barX, barY, barW, barH}, NEO_color(NEO_BG), MAX(3, SCALE1(1)), MAX(4, SCALE1(2)));
        int inset = MAX(3, SCALE1(1)) + SCALE1(2);
        int fillW = (barW - inset * 2) * overlayProgress / 100;
        if (fillW > 0)
            NEO_round_fill(screen, (SDL_Rect){barX + inset, barY + inset, fillW, barH - inset * 2}, SCALE1(2), NEO_color(NEO_YELLOW));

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

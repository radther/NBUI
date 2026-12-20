#include "keyboardprompt.hpp"

constexpr int keyboardRows = 5;
constexpr int keyboardColumns = 14;
// keyboard_layout_lowercase is the default keyboard layout
KeyboardLayout keyboardLayoutLowercase = {
    {"`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "\0"},
    {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "[", "]", "\\", "\0"},
    {"a", "s", "d", "f", "g", "h", "j", "k", "l", ";", "'", "\0", "\0", "\0"},
    {"z", "x", "c", "v", "b", "n", "m", ",", ".", "/", "\0", "\0", "\0", "\0"},
    {"shift", "space", "enter", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0"}};

// keyboard_layout_uppercase is the uppercase keyboard layout
KeyboardLayout keyboardLayoutUppercase = {
    {"~", "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "_", "+", "\0"},
    {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "{", "}", "|", "\0"},
    {"A", "S", "D", "F", "G", "H", "J", "K", "L", ":", "\"", "\0", "\0", "\0"},
    {"Z", "X", "C", "V", "B", "N", "M", "<", ">", "?", "\0", "\0", "\0", "\0"},
    {"shift", "space", "enter", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0"}};

// keyboard_layout_special is the special keyboard layout
// note that some characters are not supported by the font in use by MinUI
// so we omit those characters from the layout
KeyboardLayout keyboardLayoutSpecial = {
    {"~", "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "_", "+", "\0"},
    {"{", "}", "|", "\\", "<", ">", "?", "\"", ";", ":", "[", "]", "\\", "\0"},
    {"±", "§", "¶", "©", "®", "™", "€", "£", "¥", "¢", "¤", "\0", "\0", "\0"},
    {"°", "•", "·", "†", "‡", "¬", "¦", "¡", "\0", "\0", "\0", "\0", "\0", "\0"},
    {"shift", "space", "enter", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0", "\0"}};

KeyboardPrompt::KeyboardPrompt(const std::string &title, MenuListCallback on_confirm)
    : MenuList(MenuItemType::Custom, title, {}, nullptr, on_confirm)
{
    state = {
        .redraw = true,
        .quitting = false,
        .exit_code = ExitCode::Uninitialized,
        .keyboard = {
            .display = true,
            .row = 0,
            .col = 0,
            .layout = 0,
            .title = title}};
}

KeyboardPrompt::~KeyboardPrompt() {}

void KeyboardPrompt::drawCustom(SDL_Surface *surface, const SDL_Rect &dst, const SDL_Rect &dstTitle)
{
    drawKeyboard(surface, dst, state);

    // don't forget to reset the should_redraw flag
    state.redraw = false;
}

InputReactionHint KeyboardPrompt::handleInput(int &dirty, int &quit)
{
    if (PAD_justPressed(BTN_Y))
    {
        state.keyboard.final_text = state.keyboard.initial_text;
        state.quitting = true;
        state.exit_code = ExitCode::CancelButton;
        state.redraw = true;
        // why is this branch not exiting?
    }

    if (PAD_justPressed(BTN_MENU))
    {
        state.keyboard.final_text = state.keyboard.initial_text;
        state.redraw = false;
        state.quitting = true;
        state.exit_code = ExitCode::MenuButton;

        // todo: update quit and dirty flags
        return InputReactionHint::Exit;
    }

    handleKeyboardInput(state);
    dirty |= state.redraw;
    quit |= state.quitting;

    if (state.exit_code == ExitCode::CancelButton) {
        return InputReactionHint::Exit;
    }
    else if (state.exit_code == ExitCode::Success) {
        if(on_confirm) {
            MenuItem tmp{ListItemType::Button, state.keyboard.final_text, ""};
            return on_confirm(tmp);
        }
        return InputReactionHint::Exit;
    }
    else {
        return InputReactionHint::NoOp;
    }
}

void KeyboardPrompt::handleKeyboardInput(AppState &state)
{
    // redraw unless a key was not pressed (preserve pending redraws e.g. from setInitialText)
    bool was_dirty = state.redraw;
    state.redraw = true;

    // track current keyboard layout
    const auto &currentLayout = getCurrentLayout(state);

    int max_row = keyboardRows;
    int max_col = keyboardColumns;

    if (PAD_justRepeated(BTN_UP))
    {
        if (state.keyboard.row > 0)
        {
            int offset = calculateColumnOffset(currentLayout, state.keyboard.row, state.keyboard.row - 1);

            if (state.keyboard.row == max_row - 1)
                offset = adjustOffsetExitLastRow(offset, state.keyboard.col);
            state.keyboard.col += offset;
            state.keyboard.row--;
        }
        else
        {
            int offset = calculateColumnOffset(currentLayout, 0, max_row - 1);
            int row_length = countRowLength(currentLayout, 0);
            int center = (row_length - 1) / 2;

            if (!((row_length & 1) == 0 && state.keyboard.col == center - 1))
                offset = adjustOffsetEnterLastRow(offset, state.keyboard.col, center);
            state.keyboard.col += offset;
            state.keyboard.row = max_row - 1;
        }
        cursorRescue(state, currentLayout, max_row);
    }
    else if (PAD_justRepeated(BTN_DOWN))
    {
        if (state.keyboard.row < max_row - 1)
        {
            int offset = calculateColumnOffset(currentLayout, state.keyboard.row, state.keyboard.row + 1);
            int row_length = countRowLength(currentLayout, state.keyboard.row);
            int center = (row_length - 1) / 2;

            if (state.keyboard.row + 1 == max_row - 1 && (state.keyboard.col > center || (row_length & 1 && state.keyboard.col < center)))
            {
                offset = adjustOffsetEnterLastRow(offset, state.keyboard.col, center);
            }
            state.keyboard.col += offset;
            state.keyboard.row++;
        }
        else
        {
            int offset = calculateColumnOffset(currentLayout, max_row - 1, 0);

            offset = adjustOffsetExitLastRow(offset, state.keyboard.col);
            state.keyboard.col += offset;
            state.keyboard.row = 0;
        }
        cursorRescue(state, currentLayout, max_row);
    }
    else if (PAD_justRepeated(BTN_LEFT))
    {
        if (state.keyboard.col > 0)
        {
            state.keyboard.col--;
        }
        else
        {
            int last_col = 13;
            while (last_col >= 0 && currentLayout[state.keyboard.row][last_col].empty())
                last_col--;
            state.keyboard.col = last_col;
        }
    }
    else if (PAD_justRepeated(BTN_RIGHT))
    {
        const auto &next_key = currentLayout.at(state.keyboard.row).at(state.keyboard.col + 1);
        if (state.keyboard.col + 1 >= max_col || next_key.empty())
            state.keyboard.col = 0;
        else if (state.keyboard.col < max_col - 1)
            state.keyboard.col++;
    }
    else if (PAD_justPressed(BTN_X))
    {
        state.keyboard.final_text = state.keyboard.current_text;
        state.keyboard.display = !state.keyboard.display;
        state.redraw = true;
        state.quitting = true;
        state.exit_code = ExitCode::Success;
    }
    else if (PAD_justPressed(BTN_B))
    {
        if (!state.keyboard.current_text.empty())
            state.keyboard.current_text.pop_back();
    }
    else if (PAD_justPressed(BTN_A))
    {
        const auto &key = currentLayout.at(state.keyboard.row).at(state.keyboard.col);

        if (!key.empty())
        {
            if (key == "shift")
            {
                state.keyboard.layout = (state.keyboard.layout + 1) % 3;
            }
            else if (key == "space")
            {
                state.keyboard.current_text.append(" ");
            }
            else if (key == "enter")
            {
                state.keyboard.final_text = state.keyboard.current_text;
                state.keyboard.display = !state.keyboard.display;
                state.quitting = true;
                state.exit_code = ExitCode::Success;
            }
            else
            {
                state.keyboard.current_text.append(key);
            }
        }
    }
    else if (PAD_justPressed(BTN_SELECT))
    {
        state.keyboard.layout = (state.keyboard.layout + 1) % 3;
        const auto& nextLayout = getCurrentLayout(state);
        cursorRescue(state, nextLayout, max_row);
    }
    else
    {
        // do not redraw if no key was pressed (but preserve pending redraws)
        state.redraw = was_dirty;
    }
}

void KeyboardPrompt::cursorRescue(AppState &state, const KeyboardLayout &currentLayout, int num_rows)
{
    int num_cols = currentLayout[0].size();

    // Ensure row doesn't exceed boundaries
    if (state.keyboard.row < 0)
        state.keyboard.row = 0;
    else if (state.keyboard.row > num_rows - 1)
        state.keyboard.row = num_rows - 1;

    // Ensure column doesn't exceed maximum
    if (state.keyboard.col > num_cols - 1)
        state.keyboard.col = num_cols - 1;

    // Move left until we find a non-empty cell
    while (state.keyboard.col >= 0 && currentLayout[state.keyboard.row][state.keyboard.col].empty())
        state.keyboard.col--;

    // If we went too far left, move right until we find a non-empty cell
    if (state.keyboard.col < 0)
    {
        state.keyboard.col = 0;
        while (currentLayout[state.keyboard.row][state.keyboard.col].empty())
            state.keyboard.col++;
    }
}

int KeyboardPrompt::countRowLength(const KeyboardLayout &layout, int row)
{
    int length = 0;
    for (int i = 0; i < keyboardColumns; i++)
        if (!layout[row][i].empty())
            length++;
    return length;
}

int KeyboardPrompt::calculateColumnOffset(const KeyboardLayout &layout, int from_row, int to_row)
{
    int from_length = countRowLength(layout, from_row);
    int to_length = countRowLength(layout, to_row);
    return (to_length - from_length) / 2;
}

int KeyboardPrompt::adjustOffsetExitLastRow(int offset, int column)
{
    if (column == 0)
        return offset - 1;
    else if (column == 2)
        return offset + 1;
    return offset; // Center stays fixed
}

int KeyboardPrompt::adjustOffsetEnterLastRow(int offset, int col, int center)
{
    if (col > center)
        return offset - 1;
    else if (col < center)
        return offset + 1;
    else
        return offset;
}

const KeyboardLayout &KeyboardPrompt::getCurrentLayout(const AppState &state)
{
    if (state.keyboard.layout == 0)
        return keyboardLayoutLowercase;
    else if (state.keyboard.layout == 1)
        return keyboardLayoutUppercase;
    else
        return keyboardLayoutSpecial;
}

void KeyboardPrompt::drawKeyboard(SDL_Surface *screen, const SDL_Rect &dst, const AppState &state)
{
    // determine which keyboard layout to use based on current state
    const KeyboardLayout *currentLayout = nullptr;
    if (state.keyboard.layout == 0)
        currentLayout = &keyboardLayoutLowercase;
    else if (state.keyboard.layout == 1)
        currentLayout = &keyboardLayoutUppercase;
    else
        currentLayout = &keyboardLayoutSpecial;

    // draw the button group on the button-right
    char *hints[] = {(char *)("Y"), (char *)("EXIT"), (char *)("X"), (char *)("ENTER"), NULL};
    NEO_blitButtonGroup(hints, 1, screen, 1);

    // input field
    int pad = SCALE1(8);
    SDL_Rect input = {dst.x, dst.y, dst.w, NEO_ROW_H};
    NEO_card(screen, input, NEO_color(NEO_ROLE_SURFACE),
        NEO_border_width(), NEO_shadow_offset());
    std::string shown = state.keyboard.current_text;
    if (state.keyboard.display)
        shown += "_";
    char fitted_input[512];
    int input_text_w = input.w - pad * 2 - NEO_shadow_offset();
    if (input_text_w < 1) input_text_w = 1;
    NEO_fit_text(font.neo, shown.c_str(), fitted_input, sizeof(fitted_input), input_text_w);
    int input_ty = input.y + (input.h - TTF_FontHeight(font.neo)) / 2;
    NEO_text(screen, font.neo, fitted_input, input.x + pad, input_ty,
        input_text_w, NEO_color(NEO_ROLE_TEXT), -1);

    // keyboard layout
    int gap = SCALE1(2);
    int area_top = input.y + input.h + SCALE1(10);
    int area_bottom = dst.y + dst.h;
    int max_h = area_bottom - area_top;
    if (max_h < SCALE1(20)) max_h = SCALE1(20);
    int row_font_h = TTF_FontHeight(font.neo);
    int key_h = row_font_h + SCALE1(8);
    if (max_h < keyboardRows * key_h + (keyboardRows - 1) * gap)
    {
        int fit = (max_h - (keyboardRows - 1) * gap) / keyboardRows;
        key_h = std::max(row_font_h, fit);
    }
    if (key_h < SCALE1(12)) key_h = SCALE1(12);
    int keyboard_h = keyboardRows * key_h + (keyboardRows - 1) * gap;
    int start_y = area_top + std::max(0, (max_h - keyboard_h) / 2);

    int cell_w = (dst.w - (keyboardColumns - 1) * gap) / keyboardColumns;
    if (cell_w < SCALE1(6)) cell_w = SCALE1(6);
    int special_w = (dst.w - 2 * gap) / 3;
    if (special_w < SCALE1(10)) special_w = SCALE1(10);
    int border = MAX(2, SCALE1(1));

    for (int row = 0; row < keyboardRows; row++)
    {
        int len = countRowLength(*currentLayout, row);
        if (len <= 0) continue;
        int current_key_width = (row == keyboardRows - 1) ? special_w : cell_w;
        int total_width = len * current_key_width + (len - 1) * gap;
        int start_x = dst.x + (dst.w - total_width) / 2;

        for (int col = 0; col < len; col++)
        {
            const auto &key = (*currentLayout)[row][col];
            if (key.empty()) continue;

            SDL_Rect key_rect = {
                start_x + col * (current_key_width + gap),
                start_y + row * (key_h + gap),
                current_key_width,
                key_h
            };
            bool selected = row == state.keyboard.row && col == state.keyboard.col;
            NEO_round_card_flat(screen, key_rect,
                NEO_color(selected ? NEO_ROLE_SELECT : NEO_ROLE_SURFACE),
                border, NEO_RADIUS_SM);

            TTF_Font* key_font = selected ? font.neoBold : font.neo;
            char fitted[32];
            int max_key_w = key_rect.w - SCALE1(4);
            if (max_key_w < 1) max_key_w = 1;
            NEO_fit_text(key_font, key.c_str(), fitted, sizeof(fitted), max_key_w);
            int kh = TTF_FontHeight(key_font);
            NEO_text(screen, key_font, fitted, key_rect.x,
                key_rect.y + (key_rect.h - kh) / 2, key_rect.w,
                NEO_color(selected ? NEO_ACCENT_INK : NEO_INK), 0);
        }
    }
}

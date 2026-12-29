#include "chat.h"
#include "chat-content.h"
#include "chat-render.h"

#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace {

struct ClientChat {
    DWORD input, isComposing, readText, setWideText, placeCaret, blink, renderEntry;
    DWORD netGame, playersOffset, localName;
};

constexpr ClientChat r3Chat{0x26e8cc, 0x690a0, 0x887c0, 0x9b810, 0x84d60, 0x85b60, 0x66cf0,
                            0x26e8dc, 8, 0xa170};
constexpr ClientChat r5Chat{0x26eb84, 0x69810, 0x88ed0, 0x9bf20, 0x85470, 0x86270, 0x67470,
                            0x26eb94, 4, 0xa4e0};
constexpr BYTE renderEntryStart[]{0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x81, 0xec, 0x0c, 0x02, 0x00, 0x00};

constexpr int maxEntries = 100, pickerColumns = 10, pickerRows = 4;
constexpr int emojiCount = std::size(emojiNames);
constexpr int totalRows = (emojiCount + pickerColumns - 1) / pickerColumns;
constexpr int lastRow = totalRows - pickerRows;
constexpr LONG chatLeft = 45, chatTop = 10;
constexpr LONG emojiGap = 3;
constexpr LONG timestampTextGap = 6;
constexpr DWORD timestampBackground = 0xf02c2926;
constexpr DWORD timestampColor = 0xfff4f0eb;
constexpr size_t editTextRect = 0x68, editFaceRect = 0x78;

#pragma pack(push, 1)
struct Entry {
    int32_t timestamp;
    char prefix[28], text[ChatLine::capacity];
    BYTE reserved[64];
    int type;
    DWORD textColor, prefixColor;
};
#pragma pack(pop)
static_assert(sizeof(Entry) == 0xfc);

struct Input {
    BYTE* object;
    BYTE* edit;
    bool enabled;
};

struct Picker {
    RECT button{}, popup{}, scrollbar{};
    int cell = 0;
};

struct Layout {
    RECT lines{};
    LONG lineHeight = 0;
    int rows = 0, first = 0, offset = 0;
};

struct Font {
    ID3DXFont* object;
    LONG emojiSize, space;
    HDC dc;
};

struct Chat {
    HMODULE module = nullptr;
    const ClientChat* client = nullptr;
    BYTE* original = nullptr;
    const BYTE* editRenderer = nullptr;
    saol::ChatSettings options;
    ChatPainter* painter = nullptr;
    std::string nickname;
    WNDPROC windowProcedure = nullptr;
    BYTE* edit = nullptr;
    Picker pickerLayout;
    RECT viewport{};
    DWORD lastFrame = 0;
    const BYTE* object = nullptr;
    int rows = 0;
    float scroll = 0, backgroundOpacity = 0;
    bool pickerOpen = false, mouseDown = false;
    std::array<bool, 256> pickerKeys{};
    bool enterChar = false, escapeChar = false, tabChar = false;
    int selection = 0, firstRow = 0, wheel = 0;
    POINT mouse{-1, -1};
    IDirect3DDevice9* device = nullptr;
};

Chat gameChat;

template<class Result, class... Args>
Result member(const void* address, void* object, Args... args)
{
    using Call = Result (__fastcall *)(void*, void*, Args...);
    return reinterpret_cast<Call>(address)(object, nullptr, args...);
}

template<class Result, class... Args>
Result native(DWORD rva, void* object, Args... args)
{
    return member<Result>(reinterpret_cast<BYTE*>(gameChat.module) + rva, object, args...);
}

template<class T> T read(const BYTE* object, size_t offset)
{
    T value;
    std::memcpy(&value, object + offset, sizeof(value));
    return value;
}

template<class T> void write(BYTE* object, size_t offset, T value)
{
    std::memcpy(object + offset, &value, sizeof(value));
}

Input input()
{
    const auto module = reinterpret_cast<const BYTE*>(gameChat.module);
    auto* object = read<BYTE*>(module, gameChat.client->input);
    if (!object)
        return {};
    return {object, read<BYTE*>(object, 8), read<BOOL>(object, 0x14e0) != FALSE};
}

std::string playerName()
{
    int count = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv)
        return {};
    char name[25]{};
    for (int i = 1; i + 1 < count; ++i) {
        if (std::wstring_view(argv[i]) != L"-n")
            continue;
        WideCharToMultiByte(CP_ACP, 0, argv[i + 1], -1, name, sizeof(name), nullptr, nullptr);
        break;
    }
    LocalFree(argv);
    name[std::size(name) - 1] = '\0';
    return name;
}

std::string_view chatNickname()
{
    const auto* module = reinterpret_cast<const BYTE*>(gameChat.module);
    const auto* net = read<BYTE*>(module, gameChat.client->netGame);
    const auto* pools = net ? read<BYTE*>(net, 0x3de) : nullptr;
    auto* players = pools ? read<BYTE*>(pools, gameChat.client->playersOffset) : nullptr;
    const char* name = players ? native<const char*>(gameChat.client->localName, players) : nullptr;
    return name && *name ? std::string_view(name, strnlen(name, 24)) : std::string_view(gameChat.nickname);
}

bool editing(const Input& current)
{
    return current.enabled && current.edit && read<bool>(current.edit, 4);
}

void closePicker()
{
    gameChat.pickerOpen = false;
    gameChat.pickerLayout.popup = {};
    gameChat.wheel = 0;
    gameChat.mouse = {-1, -1};
}

int pickerItem(const Picker& picker, POINT point)
{
    if (!PtInRect(&picker.popup, point))
        return -1;
    const LONG x = point.x - picker.popup.left - 8, y = point.y - picker.popup.top - 8;
    if (x < 0 || x >= picker.cell * pickerColumns || y < 0 || y >= picker.cell * pickerRows)
        return -1;
    const int index = (gameChat.firstRow + y / picker.cell) * pickerColumns + x / picker.cell;
    return index < emojiCount ? index : -1;
}

void scrollPicker(int row)
{
    gameChat.firstRow = std::clamp(row, 0, lastRow);
    const int first = gameChat.firstRow * pickerColumns;
    const int last = std::min(emojiCount, first + pickerRows * pickerColumns) - 1;
    gameChat.selection = std::clamp(gameChat.selection, first, last);
}

void movePicker(int offset)
{
    gameChat.selection = std::clamp(gameChat.selection + offset, 0, emojiCount - 1);
    const int row = gameChat.selection / pickerColumns;
    gameChat.firstRow = std::clamp(gameChat.firstRow, std::max(0, row - pickerRows + 1), std::min(row, lastRow));
    gameChat.mouse = {-1, -1};
}

bool insertEmoji(const Input& current, int index)
{
    wchar_t text[512]{};
    if (FAILED(native<HRESULT>(gameChat.client->readText, current.edit, text, std::size(text))))
        return false;
    const std::wstring_view existing(text, wcsnlen(text, std::size(text)));
    const int caret = read<int>(current.edit, 0x119), start = read<int>(current.edit, 0x11e);
    if (caret < 0 || start < 0 || std::max(start, caret) > static_cast<int>(existing.size()))
        return false;
    std::wstring next(existing);
    const auto name = emojiNames[index];
    std::wstring code{L':'};
    code.append(name.begin(), name.end());
    code += L':';
    const int selection = std::min(caret, start);
    next.replace(selection, std::abs(caret - start), code);
    const auto length = WideCharToMultiByte(CP_ACP, 0, next.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (length < 2 || length > 129 || !native<bool>(gameChat.client->setWideText, current.edit + 0x4d, next.c_str()))
        return false;
    write(current.edit, 0x122, 0);
    const int end = selection + static_cast<int>(code.size());
    native<void>(gameChat.client->placeCaret, current.edit, end);
    write(current.edit, 0x11e, end);
    native<void>(gameChat.client->blink, current.edit);
    return true;
}

void chooseEmoji(const Input& current, int index)
{
    try {
        insertEmoji(current, index);
    } catch (...) {
    }
}

POINT mousePosition(HWND window, UINT message, LPARAM position)
{
    POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (message == WM_MOUSEWHEEL)
        ScreenToClient(window, &point);
    RECT client{};
    const auto& view = gameChat.viewport;
    if (GetClientRect(window, &client) && client.right > 0 && client.bottom > 0) {
        point.x = view.left + MulDiv(point.x, view.right - view.left, client.right);
        point.y = view.top + MulDiv(point.y, view.bottom - view.top, client.bottom);
    }
    return point;
}

LRESULT windowMessage(HWND window, UINT message, WPARAM key, LPARAM position)
{
    const auto original = gameChat.windowProcedure;
    if (message == WM_NCDESTROY || message == WM_KILLFOCUS || (message == WM_ACTIVATEAPP && !key)) {
        gameChat.mouseDown = false;
        gameChat.pickerKeys.fill(false);
        gameChat.enterChar = gameChat.escapeChar = gameChat.tabChar = false;
        closePicker();
        gameChat.pickerLayout = {};
        gameChat.lastFrame = 0;
        gameChat.edit = nullptr;
        gameChat.device = nullptr;
        return original(window, message, key, position);
    } else if (message == WM_CANCELMODE || message == WM_CAPTURECHANGED || message == WM_SIZE) {
        gameChat.mouseDown = false;
        closePicker();
        gameChat.pickerLayout = {};
    }
    if (message == WM_LBUTTONUP && gameChat.mouseDown) {
        gameChat.mouseDown = false;
        return 0;
    }
    if (message == WM_KEYUP && key < gameChat.pickerKeys.size() && gameChat.pickerKeys[key]) {
        gameChat.pickerKeys[key] = false;
        return 0;
    }
    const bool enter = key == VK_RETURN || (message == WM_CHAR && key == '\n');
    const bool escape = key == VK_ESCAPE;
    const bool tab = key == VK_TAB;
    if (enter || escape || tab) {
        const bool held = gameChat.pickerKeys[enter ? VK_RETURN : escape ? VK_ESCAPE : VK_TAB];
        bool& pending = enter ? gameChat.enterChar : escape ? gameChat.escapeChar : gameChat.tabChar;
        if (message == WM_CHAR && (held || pending)) {
            pending = false;
            return 0;
        }
        if (message == WM_KEYDOWN)
            pending = held;
    }

    const auto current = input();
    if (!gameChat.lastFrame || GetTickCount() - gameChat.lastFrame > 250 ||
        !editing(current) || current.edit != gameChat.edit) {
        closePicker();
        gameChat.pickerLayout = {};
        return original(window, message, key, position);
    }
    if (gameChat.pickerOpen && native<bool>(gameChat.client->isComposing, current.object))
        closePicker();
    if ((message == WM_KEYDOWN && (key == VK_F5 || key == VK_F10)) ||
        (message == WM_KEYUP && (key == VK_F6 || key == VK_F7 || key == VK_RETURN))) {
        closePicker();
        return original(window, message, key, position);
    }
    const auto& picker = gameChat.pickerLayout;
    if (message == WM_KEYDOWN && tab && !IsRectEmpty(&picker.button) &&
        GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 &&
        !native<bool>(gameChat.client->isComposing, current.object)) {
        if (!(position & (1u << 30)))
            gameChat.pickerOpen = true;
        gameChat.pickerKeys[VK_TAB] = gameChat.tabChar = true;
        return 0;
    }
    if (message == WM_CHAR && (key == 1 || key == 5) && GetKeyState(VK_CONTROL) < 0 &&
        GetKeyState(VK_MENU) >= 0 && !native<bool>(gameChat.client->isComposing, current.object)) {
        if (key == 5) {
            if (!(position & (1u << 30)) && !IsRectEmpty(&picker.button))
                gameChat.pickerOpen = true;
            return 0;
        }
        wchar_t text[512]{};
        if (SUCCEEDED(native<HRESULT>(gameChat.client->readText, current.edit, text, std::size(text)))) {
            native<void>(gameChat.client->placeCaret, current.edit, static_cast<int>(wcsnlen(text, std::size(text))));
            write(current.edit, 0x11e, 0);
            native<void>(gameChat.client->blink, current.edit);
            return 0;
        }
    }

    if (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK ||
        message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN)
        gameChat.mouse = mousePosition(window, message, position);
    if ((message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) && PtInRect(&picker.button, gameChat.mouse)) {
        gameChat.mouseDown = true;
        if (message == WM_LBUTTONDOWN && !native<bool>(gameChat.client->isComposing, current.object)) {
            if (gameChat.pickerOpen)
                closePicker();
            else
                gameChat.pickerOpen = true;
        }
        return 0;
    }
    if (gameChat.pickerOpen) {
        if ((message == WM_KEYDOWN || message == WM_CHAR) && (enter || escape)) {
            if (message == WM_KEYDOWN) {
                gameChat.pickerKeys[key] = true;
                (enter ? gameChat.enterChar : gameChat.escapeChar) = true;
            }
            const int hover = pickerItem(picker, gameChat.mouse);
            if (escape)
                closePicker();
            else if (!(position & (1u << 30)))
                chooseEmoji(current, hover >= 0 ? hover : gameChat.selection);
            return 0;
        }
        if (message == WM_KEYDOWN && key >= VK_LEFT && key <= VK_DOWN) {
            constexpr int moves[]{-1, -pickerColumns, 1, pickerColumns};
            movePicker(moves[key - VK_LEFT]);
            gameChat.pickerKeys[key] = true;
            return 0;
        }
        switch (message) {
        case WM_MOUSEWHEEL:
            gameChat.mouse = mousePosition(window, message, position);
            if (PtInRect(&picker.popup, gameChat.mouse)) {
                gameChat.wheel += GET_WHEEL_DELTA_WPARAM(key);
                scrollPicker(gameChat.firstRow - gameChat.wheel / WHEEL_DELTA);
                gameChat.wheel %= WHEEL_DELTA;
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (PtInRect(&picker.popup, gameChat.mouse)) {
                gameChat.mouseDown = true;
                if (PtInRect(&picker.scrollbar, gameChat.mouse)) {
                    const LONG position = gameChat.mouse.y - picker.scrollbar.top;
                    scrollPicker(MulDiv(position, lastRow, picker.scrollbar.bottom - picker.scrollbar.top - 1));
                } else if (const int item = pickerItem(picker, gameChat.mouse); item >= 0) {
                    gameChat.selection = item;
                    chooseEmoji(current, item);
                }
                return 0;
            }
            closePicker();
            break;
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
            if (!PtInRect(&picker.popup, gameChat.mouse))
                closePicker();
            break;
        }
    }
    if (message == WM_KEYDOWN && key < gameChat.pickerKeys.size() && gameChat.pickerKeys[key])
        return 0;
    return original(window, message, key, position);
}

Picker layoutPicker(const RECT& view, const RECT& bounds, const RECT& button, bool open)
{
    Picker picker;
    picker.button = button;
    if (!open)
        return picker;
    const LONG above = bounds.top - 5;
    const LONG below = bounds.bottom + 5;
    const LONG roomAbove = above - view.top - 6, roomBelow = view.bottom - below - 6;
    picker.cell = std::clamp((std::max(roomAbove, roomBelow) - 36) / pickerRows, 14L,
                             std::min(32L, (view.right - view.left - 38) / pickerColumns));
    const LONG width = picker.cell * pickerColumns + 26, height = picker.cell * pickerRows + 36;
    const LONG left = std::clamp(picker.button.right - width, view.left + 6, view.right - width - 6);
    const LONG top = height <= roomBelow ? below : std::clamp(above - height, view.top + 6, view.bottom - height - 6);
    const LONG right = left + width;
    picker.popup = {left, top, right, top + height};
    picker.scrollbar = {right - 16, top + 8, right - 4, top + 8 + picker.cell * pickerRows};
    return picker;
}

void paintPicker(ChatPainter& painter, ID3DXSprite* sprite, ID3DXFont* font, const Picker& picker)
{
    const auto& mouse = gameChat.mouse;
    const auto& button = picker.button;
    const RECT icon{button.left + 3, button.top + 3, button.right - 3, button.bottom - 3};
    painter.smiley(sprite, icon, PtInRect(&button, mouse) ? 0xffd0d0d0 : 0xff606060);
    if (IsRectEmpty(&picker.popup))
        return;

    painter.roundedBox(sprite, picker.popup, 8, 0xec211e1c);
    const int hover = pickerItem(picker, mouse);
    const int first = gameChat.firstRow * pickerColumns;
    const int selected = hover >= 0 ? hover : gameChat.selection;
    for (int i = 0; i < pickerRows * pickerColumns && first + i < emojiCount; ++i) {
        const LONG x = picker.popup.left + 8 + i % pickerColumns * picker.cell;
        const LONG y = picker.popup.top + 8 + i / pickerColumns * picker.cell;
        if (first + i == selected)
            painter.roundedBox(sprite, {x, y, x + picker.cell, y + picker.cell}, 6, 0xff504035);
        painter.emoji(sprite, first + i, x + 3, y + 3, picker.cell - 6);
    }

    const auto& bar = picker.scrollbar;
    const LONG track = bar.bottom - bar.top;
    const LONG thumb = std::max(12, MulDiv(track, pickerRows, totalRows));
    const LONG top = bar.top + MulDiv(track - thumb, gameChat.firstRow, lastRow);
    painter.box(sprite, {bar.left + 4, bar.top, bar.right - 4, bar.bottom}, 0xff4c433e);
    painter.box(sprite, {bar.left + 3, top, bar.right - 3, top + thumb}, 0xffc38142);

    if (font) {
        char label[40];
        const auto name = emojiNames[selected];
        std::snprintf(label, sizeof(label), ":%.*s:", static_cast<int>(name.size()), name.data());
        RECT area{picker.popup.left + 8, bar.bottom + 3, picker.popup.right - 8, picker.popup.bottom};
        font->DrawTextA(sprite, label, -1, &area, DT_SINGLELINE, 0xfff7f4f0);
    }
}

std::string_view lineText(const char* text, size_t size)
{
    return {text, strnlen(text, size)};
}

bool hasText(const Entry& entry)
{
    return entry.type == 2 || entry.type == 4 || entry.type == 8;
}

std::string_view prefix(const Entry& entry)
{
    return entry.type == 2 ? lineText(entry.prefix, sizeof(entry.prefix)) : std::string_view{};
}

bool timestamp(const Entry& entry, wchar_t (&stamp)[6])
{
    if (!gameChat.options.timestamps || (entry.type == 2 && !entry.prefix[0]))
        return false;
    std::tm local{};
    const std::time_t time = entry.timestamp;
    return localtime_s(&local, &time) == 0 && std::wcsftime(stamp, std::size(stamp), L"%H:%M", &local) != 0;
}

ID3DXFont* chatFont(const BYTE* chat)
{
    const auto* fonts = read<BYTE*>(chat, 0x63a2);
    return fonts ? read<ID3DXFont*>(fonts, 0) : nullptr;
}

LONG nativeWidth(ID3DXFont* font, const char* text)
{
    RECT measured{};
    font->DrawTextA(nullptr, text, -1, &measured, DT_CALCRECT, 0xff000000);
    return measured.right - measured.left;
}

Font fontLayout(ID3DXFont* font, LONG lineHeight)
{
    const auto dc = font->GetDC();
    SIZE space{};
    if (!dc || !GetTextExtentPoint32A(dc, " ", 1, &space))
        space.cx = nativeWidth(font, "x x") - nativeWidth(font, "xx");
    return {font, std::max(1L, lineHeight - 2), std::max(1L, space.cx), dc};
}

LONG messageWidth(const Font& font, const std::string& text)
{
    if (text.empty())
        return 0;
    SIZE measured{};
    if (font.dc && GetTextExtentPoint32A(font.dc, text.data(), static_cast<int>(text.size()), &measured))
        return measured.cx;
    return nativeWidth(font.object, (text + 'x').c_str()) - nativeWidth(font.object, "x");
}

struct InlineEmoji {
    int index;
    LONG x;
};

struct Message {
    std::string text;
    std::vector<InlineEmoji> icons;
    LONG width = 0;
};

std::string withoutColors(std::string_view text)
{
    std::string plain;
    uint32_t color = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (colorTag(text.substr(i), color))
            i += 7;
        else
            plain += text[i];
    }
    return plain;
}

Message formatMessage(std::string_view text, DWORD textColor, std::string_view nickname, const Font& font)
{
    Message message;
    const ChatLine line(text, textColor | 0xff000000, nickname);
    std::string plain;
    if (line.decorated()) {
        DWORD active = textColor | 0xff000000;
        const LONG spaces = (font.emojiSize + 2 * emojiGap + font.space - 1) / font.space;
        const LONG inset = (spaces * font.space - font.emojiSize) / 2;
        line.runs([&](std::string_view part, uint32_t color) {
            if (color != active) {
                char tag[9];
                std::snprintf(tag, sizeof(tag), "{%06X}", static_cast<unsigned>(color & 0xffffff));
                message.text += tag;
                active = color;
            }
            plain += part;
            message.text += part;
        }, [&](int index) {
            message.icons.push_back({index, messageWidth(font, plain) + inset});
            plain.append(spaces, ' ');
            message.text.append(spaces, ' ');
        });
    }
    if (!line.decorated() || message.text.size() > 511) {
        message.text = text;
        plain = withoutColors(text);
        message.icons.clear();
    }
    const size_t last = plain.find_last_not_of(' ');
    if (last != std::string::npos) {
        plain.resize(last + 1);
        message.width = messageWidth(font, plain);
    }
    if (!message.icons.empty())
        message.width = std::max(message.width, message.icons.back().x + font.emojiSize);
    return message;
}

struct RenderedLine {
    const Entry* entry;
    LONG y;
    std::string prefix;
    Message message;
    wchar_t stamp[6]{};
    LONG stampWidth = 0;
    LONG textLeft = chatLeft, messageLeft = chatLeft, right = chatLeft;
};

LONG centeredTop(const RECT& row, LONG height)
{
    return row.top + (row.bottom - row.top - height) / 2;
}

RenderedLine formatLine(const Entry& entry, LONG y, const TimestampPill& pill, const Font& font, std::string_view nickname)
{
    RenderedLine line{&entry, y, std::string(prefix(entry)),
                      formatMessage(lineText(entry.text, sizeof(entry.text)), entry.textColor, nickname, font)};
    if (timestamp(entry, line.stamp)) {
        RECT measured{};
        if (font.object->DrawTextW(nullptr, line.stamp, -1, &measured, DT_CALCRECT | DT_SINGLELINE, timestampColor) > 0 &&
            measured.right > measured.left) {
            line.stampWidth = measured.right - measured.left;
            line.right += pill.width(line.stampWidth);
            line.textLeft = line.right + timestampTextGap;
        }
    }
    line.messageLeft = line.textLeft;
    if (!line.prefix.empty()) {
        line.right = line.textLeft + nativeWidth(font.object, line.prefix.c_str());
        line.messageLeft = line.right + 5;
    }
    if (line.message.width)
        line.right = line.messageLeft + line.message.width;
    return line;
}

void paintTimestamp(const RenderedLine& line, const RECT& row, const TimestampPill& pill, ID3DXFont* font, ID3DXSprite* sprite)
{
    D3DXMATRIX saved;
    if (FAILED(sprite->GetTransform(&saved)))
        return;
    const LONG top = centeredTop(row, pill.height);
    const LONG x = row.left + pill.padding;
    const float y = row.top + (row.bottom - row.top - pill.textHeight) / 2.f;
    auto transform = saved;
    transform._11 *= pill.scale;
    transform._12 *= pill.scale;
    transform._21 *= pill.scale;
    transform._22 *= pill.scale;
    transform._41 += saved._11 * x + saved._21 * y;
    transform._42 += saved._12 * x + saved._22 * y;
    gameChat.painter->roundedBox(sprite, {row.left, top, row.left + pill.width(line.stampWidth), top + pill.height},
                                 pill.height / 2, timestampBackground);
    if (SUCCEEDED(sprite->SetTransform(&transform))) {
        RECT area{0, 0, line.stampWidth, row.bottom - row.top - 1};
        font->DrawTextW(sprite, line.stamp, -1, &area, DT_NOCLIP | DT_SINGLELINE, timestampColor);
        sprite->SetTransform(&saved);
    }
}

void paintLine(BYTE* chat, const RenderedLine& line, LONG lineHeight, const TimestampPill& pill,
               const Font& font, ID3DXSprite* sprite)
{
    auto& painter = *gameChat.painter;
    const RECT row{chatLeft, line.y, 550, line.y + lineHeight};
    if (line.stampWidth)
        paintTimestamp(line, row, pill, font.object, sprite);
    const auto draw = [&](const char* text, LONG x, DWORD color) {
        auto area = row;
        area.left = x;
        area.right = std::max(area.right, x + 1);
        native<void>(gameChat.client->renderEntry, chat, text, area, color);
    };
    if (!line.prefix.empty())
        draw(line.prefix.c_str(), line.textLeft, line.entry->prefixColor);
    if (!line.message.text.empty())
        draw(line.message.text.c_str(), line.messageLeft, line.entry->textColor);
    for (const auto& icon : line.message.icons)
        painter.emoji(sprite, icon.index, line.messageLeft + icon.x, centeredTop(row, font.emojiSize), font.emojiSize);
}

template<class Draw>
void drawLines(const Layout& layout, const Entry* entries, const Draw& draw)
{
    const int end = std::min(layout.first + layout.rows + (layout.offset != 0), maxEntries);
    for (int i = layout.first; i < end; ++i) {
        const LONG y = chatTop + (i - layout.first) * layout.lineHeight - layout.offset;
        if (y >= layout.lines.bottom)
            break;
        if (hasText(entries[i]))
            draw(entries[i], y);
    }
}

struct Scene {
    IDirect3DDevice9* device;
    const HRESULT result = device->BeginScene();
    ~Scene() { if (SUCCEEDED(result)) device->EndScene(); }
    bool available() const { return SUCCEEDED(result) || result == D3DERR_INVALIDCALL; }
};

struct Sprite {
    ID3DXSprite* object;
    const HRESULT result = object->Begin(D3DXSPRITE_ALPHABLEND);
    ~Sprite() { if (SUCCEEDED(result)) object->End(); }
};

struct Scissor {
    IDirect3DDevice9* device;
    DWORD enabled = FALSE;
    RECT prior{};
    bool saved = SUCCEEDED(device->GetRenderState(D3DRS_SCISSORTESTENABLE, &enabled)) &&
                 SUCCEEDED(device->GetScissorRect(&prior));

    void clip(const RECT& area)
    {
        if (saved && SUCCEEDED(device->SetScissorRect(&area)))
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    }

    ~Scissor()
    {
        if (saved) {
            device->SetScissorRect(&prior);
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, enabled);
        }
    }
};

RECT backgroundArea(const std::vector<RenderedLine>& lines, const RECT& visible, const RECT& viewport, LONG lineHeight)
{
    constexpr LONG paddingX = 9, paddingY = 6;
    RECT content{};
    for (const auto& line : lines) {
        if (line.right <= chatLeft)
            continue;
        RECT row{chatLeft, line.y, line.right, line.y + lineHeight};
        if (IntersectRect(&row, &row, &visible))
            UnionRect(&content, &content, &row);
    }
    if (!IsRectEmpty(&content)) {
        InflateRect(&content, paddingX, paddingY);
        IntersectRect(&content, &content, &viewport);
    }
    return content;
}

bool paintNative(BYTE* chat, IDirect3DDevice9* device, ID3DXSprite* textSprite, ID3DXFont* font,
                 const Layout& layout, const RECT& viewport, const Entry* entries, std::string_view nickname)
{
    if (!font || !textSprite)
        return false;
    const DWORD alpha = std::lround(gameChat.backgroundOpacity * 146);
    const auto metrics = fontLayout(font, layout.lineHeight);
    const auto pill = timestampPill(layout.lineHeight);
    std::vector<RenderedLine> lines;
    lines.reserve(layout.rows + 1);
    bool needsAtlas = alpha != 0;
    drawLines(layout, entries, [&](const Entry& entry, LONG y) {
        lines.push_back(formatLine(entry, y, pill, metrics, nickname));
        needsAtlas |= lines.back().stampWidth || !lines.back().message.icons.empty();
    });
    if (needsAtlas && !gameChat.painter->loadAtlas(device))
        return false;

    const Scene scene{device};
    if (!scene.available())
        return false;
    Scissor scissor{device};
    const Sprite sprite{textSprite};
    if (FAILED(sprite.result))
        return false;
    const RECT visible = layout.offset ? layout.lines : viewport;
    if (alpha) {
        const auto area = backgroundArea(lines, visible, viewport, layout.lineHeight);
        gameChat.painter->roundedBox(textSprite, area, 8, (alpha << 24) | 0x181614);
        textSprite->Flush();
    }
    if (layout.offset && !IsRectEmpty(&visible))
        scissor.clip(visible);
    for (const auto& line : lines)
        paintLine(chat, line, layout.lineHeight, pill, metrics, textSprite);
    if (layout.offset)
        textSprite->Flush();
    return true;
}

bool renderChatEdit(BYTE* edit, IDirect3DDevice9* device, float elapsed)
{
    const auto current = input();
    if (!editing(current) || current.edit != edit ||
        gameChat.edit != edit || gameChat.device != device ||
        native<bool>(gameChat.client->isComposing, current.object) ||
        std::memcmp(gameChat.editRenderer, chatEditStart, sizeof(chatEditStart)))
        return false;

    const auto* dialog = read<BYTE*>(edit, 0x18);
    const auto* manager = dialog ? read<BYTE*>(dialog, 0x13a) : nullptr;
    auto* sprite = manager ? read<ID3DXSprite*>(manager, 4) : nullptr;
    auto& painter = *gameChat.painter;
    if (!sprite || !painter.loadAtlas(device))
        return false;

    const LONG x = read<LONG>(dialog, 0x116), y = read<LONG>(dialog, 0x11a) +
        (read<bool>(dialog, 0x14) ? read<LONG>(dialog, 0x126) : 0);
    const auto screen = [&](RECT area) {
        OffsetRect(&area, x, y);
        return area;
    };
    const LONG left = read<LONG>(edit, 8), top = read<LONG>(edit, 12);
    const auto bounds = screen({left, top, left + read<LONG>(edit, 16), top + read<LONG>(edit, 20)});
    const auto face = screen(read<RECT>(edit, editFaceRect));
    const auto text = read<RECT>(edit, editTextRect);
    const auto layout = chatInputLayout(gameChat.viewport, bounds, face, screen(text));
    if (IsRectEmpty(&layout.button))
        return false;

    const auto picker = layoutPicker(gameChat.viewport, bounds, layout.button, gameChat.pickerOpen);
    constexpr auto textRight = editTextRect + offsetof(RECT, right);
    write(edit, textRight, layout.textRight - x);
    member<void>(gameChat.editRenderer, edit, device, elapsed);
    write(edit, textRight, text.right);

    const D3DXMATRIX identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    D3DXMATRIX saved;
    if (SUCCEEDED(sprite->GetTransform(&saved)) && SUCCEEDED(sprite->SetTransform(&identity))) {
        paintPicker(painter, sprite, chatFont(gameChat.object), picker);
        sprite->SetTransform(&saved);
        gameChat.pickerLayout = picker;
    } else {
        closePicker();
        gameChat.pickerLayout = {};
    }
    return true;
}

bool render(BYTE* chat)
{
    auto* scrollbar = read<BYTE*>(chat, 0x11e);
    auto* device = read<IDirect3DDevice9*>(chat, 0x63ae);
    const int mode = read<int>(chat, 8);
    const int rows = read<int>(chat, 0);
    const LONG height = read<LONG>(chat, 0x63e2);
    const auto base = reinterpret_cast<const BYTE*>(gameChat.module);
    if (!scrollbar || !device || (mode < 0 || mode > 2) || rows < 1 || rows > maxEntries ||
        height < 1 || height > 128 || std::memcmp(gameChat.original, chatDrawStart, sizeof(chatDrawStart)))
        return false;

    D3DVIEWPORT9 view{};
    if (FAILED(device->GetViewport(&view)) || view.Width < 320 || view.Height < 240 ||
        view.Width > 16384 || view.Height > 16384)
        return false;
    const RECT viewport{static_cast<LONG>(view.X), static_cast<LONG>(view.Y),
                        static_cast<LONG>(view.X + view.Width), static_cast<LONG>(view.Y + view.Height)};
    const DWORD now = GetTickCount();
    const auto current = input();
    const bool active = editing(current);
    const DWORD elapsed = now - gameChat.lastFrame;
    if (elapsed > 250 || !active || current.edit != gameChat.edit || device != gameChat.device ||
        !EqualRect(&viewport, &gameChat.viewport) ||
        (gameChat.pickerOpen && native<bool>(gameChat.client->isComposing, current.object)))
        closePicker();
    const float fadeStep = std::min<DWORD>(elapsed, 150) / 150.f;
    gameChat.backgroundOpacity = gameChat.options.backgroundWhileTyping
        ? std::clamp(gameChat.backgroundOpacity + (active ? fadeStep : -fadeStep), 0.f, 1.f)
        : 0.f;
    auto* sprite = read<ID3DXSprite*>(chat, 0x63a6);
    auto* font = chatFont(chat);
    const int rawTrack = read<int>(scrollbar, 0x8e);
    const int track = rows < maxEntries ? std::clamp(rawTrack, 1, maxEntries - rows) : 0;
    if (gameChat.object != chat || elapsed > 250 || gameChat.rows != rows)
        gameChat.scroll = static_cast<float>(track);
    else
        gameChat.scroll += (track - gameChat.scroll) * (1.0f - std::exp(-static_cast<float>(std::min<DWORD>(elapsed, 50)) / 46.0f));
    const LONG lineHeight = height + 1;
    const int pixel = static_cast<int>(std::lround(gameChat.scroll * lineHeight));
    Layout layout{{chatLeft - 3, chatTop - 3, viewport.right, std::min(chatTop + rows * lineHeight, viewport.bottom)},
                  lineHeight, rows, pixel / lineHeight, pixel % lineHeight};
    IntersectRect(&layout.lines, &layout.lines, &viewport);

    const auto* entries = reinterpret_cast<const Entry*>(chat + 0x132);
    const auto nickname = chatNickname();
    bool custom = rawTrack != track || pixel != track * lineHeight ||
                  gameChat.backgroundOpacity > 0.f || gameChat.options.timestamps || read<bool>(chat, 0xc);
    if (mode && !custom)
        drawLines(layout, entries, [&](const Entry& entry, LONG) {
            if (!custom)
                custom = ChatLine(lineText(entry.text, sizeof(entry.text)), entry.textColor, nickname).decorated();
        });

    const bool replaced = mode && custom &&
                          !std::memcmp(base + gameChat.client->renderEntry, renderEntryStart, sizeof(renderEntryStart)) &&
                          paintNative(chat, device, sprite, font, layout, viewport, entries, nickname);
    if (replaced) {
        const auto table = read<const BYTE*>(scrollbar, 0);
        member<void>(read<void*>(table, 0x40), scrollbar, rawTrack != maxEntries - rows || current.enabled);
        write(chat, 0x12e, chatTop + (rows + 1) * lineHeight);
    } else {
        member<void>(gameChat.original, chat);
    }
    gameChat.pickerLayout = {};
    gameChat.viewport = viewport;
    gameChat.device = device;
    gameChat.edit = active ? current.edit : nullptr;
    gameChat.rows = rows;
    gameChat.object = chat;
    gameChat.lastFrame = now;
    return true;
}

}

bool prepareChat(HMODULE module, HMODULE assets, bool r5, DWORD original, saol::ChatSettings options)
{
    auto nickname = playerName();
    auto painter = std::make_unique<ChatPainter>();
    if (!painter->prepare(assets))
        return false;
    gameChat.module = module;
    gameChat.client = r5 ? &r5Chat : &r3Chat;
    gameChat.original = reinterpret_cast<BYTE*>(module) + original;
    gameChat.options = options;
    gameChat.nickname = std::move(nickname);
    gameChat.painter = painter.release();
    return true;
}

void setChatWindowProcedure(WNDPROC original)
{
    gameChat.windowProcedure = original;
}

void setChatEditRenderer(const BYTE* original)
{
    gameChat.editRenderer = original;
}

LRESULT CALLBACK chatWindow(HWND window, UINT message, WPARAM key, LPARAM position)
{
    return windowMessage(window, message, key, position);
}

void __fastcall drawChatEdit(BYTE* edit, void*, IDirect3DDevice9* device, float elapsed)
{
    if (edit == gameChat.edit) {
        if (renderChatEdit(edit, device, elapsed))
            return;
        closePicker();
        gameChat.pickerLayout = {};
    }
    member<void>(gameChat.editRenderer, edit, device, elapsed);
}

void __fastcall drawChat(void* chat, void*)
{
    if (!chat)
        return;
    try {
        if (render(static_cast<BYTE*>(chat)))
            return;
    } catch (...) {
    }
    gameChat.lastFrame = 0;
    gameChat.backgroundOpacity = 0;
    gameChat.edit = nullptr;
    closePicker();
    gameChat.pickerLayout = {};
    gameChat.device = nullptr;
    member<void>(gameChat.original, chat);
}

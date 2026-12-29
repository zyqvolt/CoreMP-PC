#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string_view>
#include "emoji-names.h"

template<class Rect>
struct ChatInputLayout {
    Rect button;
    decltype(Rect::right) textRight;
};

template<class Rect>
ChatInputLayout<Rect> chatInputLayout(const Rect& view, const Rect& box, const Rect& face, const Rect& text)
{
    const auto height = box.bottom - box.top;
    const auto size = std::min(height - 8, face.bottom - face.top);
    const auto right = std::min(box.right - 4, face.right);
    const auto top = box.top + (height - size) / 2;
    if (size < 12 || right - size - 4 <= text.left || right > view.right ||
        right - size < std::max(face.left, view.left) || top < std::max(face.top, view.top) ||
        top + size > view.bottom || top + size > face.bottom)
        return {{}, text.right};
    return {{right - size, top, right, top + size}, std::min(text.right, right - size - 4)};
}

struct TimestampPill {
    static constexpr float scale = 0.93f;
    static constexpr int padding = 5;
    int height;
    float textHeight;

    int width(int textWidth) const
    {
        return static_cast<int>(std::ceil(textWidth * scale)) + 2 * padding;
    }
};

inline TimestampPill timestampPill(int lineHeight)
{
    return {lineHeight - 1, (lineHeight - 1) * TimestampPill::scale};
}

inline int emojiIndex(std::string_view name)
{
    if (name == "thumbsup") name = "+1";
    if (name == "thumbsdown") name = "-1";
    if (name == "laughing_face") name = "laughing";
    for (size_t i = 0; i < std::size(emojiNames); ++i)
        if (emojiNames[i] == name)
            return static_cast<int>(i);
    return -1;
}

inline bool colorTag(std::string_view text, uint32_t& color)
{
    if (text.size() < 8 || text[0] != '{' || text[7] != '}')
        return false;
    uint32_t value = 0;
    for (const char ch : text.substr(1, 6)) {
        if (ch >= '0' && ch <= '9')
            value = (value << 4) + ch - '0';
        else if ((ch | 32) >= 'a' && (ch | 32) <= 'f')
            value = (value << 4) + (ch | 32) - 'a' + 10;
        else
            return false;
    }
    color = 0xff000000 | value;
    return true;
}

inline constexpr uint32_t mentionColor = 0xfff28c18;

class ChatLine {
public:
    static constexpr size_t capacity = 144;

    ChatLine(std::string_view text, uint32_t color, std::string_view nickname)
    {
        for (size_t i = 0; i < text.size() && length_ < capacity; ++i) {
            if (colorTag(text.substr(i), color)) {
                i += 7;
                continue;
            }
            int icon = -1;
            if (text[i] == ':') {
                const size_t end = text.find(':', i + 1);
                if (end != text.npos && end - i <= 36)
                    icon = emojiIndex(text.substr(i + 1, end - i - 1));
                if (icon >= 0)
                    i = end;
            }
            plain_[length_] = icon < 0 ? text[i] : '\0';
            colors_[length_] = color;
            icons_[length_++] = icon;
            emoji_ |= icon >= 0;
        }
        if (nickname.empty() || nickname.size() > length_)
            return;
        for (size_t i = 0; i + nickname.size() <= length_; ++i) {
            const size_t end = i + nickname.size();
            if ((i && nameChar(plain_[i - 1])) || (end < length_ && nameChar(plain_[end])))
                continue;
            size_t j = 0;
            while (j < nickname.size() && lower(plain_[i + j]) == lower(nickname[j]))
                ++j;
            if (j == nickname.size()) {
                std::fill(colors_ + i, colors_ + end, mentionColor);
                mentioned_ = true;
                i = end - 1;
            }
        }
    }

    bool decorated() const { return emoji_ || mentioned_; }
    bool hasEmoji() const { return emoji_; }

    template<class Text, class Emoji>
    void runs(Text text, Emoji emoji) const
    {
        for (size_t i = 0; i < length_;) {
            if (icons_[i] >= 0) {
                emoji(icons_[i++]);
                continue;
            }
            size_t end = i + 1;
            while (end < length_ && icons_[end] < 0 && colors_[end] == colors_[i])
                ++end;
            text(std::string_view(plain_ + i, end - i), colors_[i]);
            i = end;
        }
    }

private:
    static unsigned char lower(unsigned char ch)
    {
        return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
    }

    static bool nameChar(unsigned char ch)
    {
        if ((lower(ch) >= 'a' && lower(ch) <= 'z') || (ch >= '0' && ch <= '9'))
            return true;
        return std::string_view("_[]()$=").find(ch) != std::string_view::npos;
    }

    char plain_[capacity];
    uint32_t colors_[capacity];
    int icons_[capacity];
    size_t length_ = 0;
    bool emoji_ = false, mentioned_ = false;
};

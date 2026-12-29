#include "../chat-content.h"
#include "../../launcher/chat-settings.h"

#include <cassert>
#include <string>

struct Rect {
    int left, top, right, bottom;
};

void testChatLayout(const Rect& view, int fontHeight)
{
    const int width = std::min(800, view.right * 3 / 5);
    const Rect input{40, 200, 40 + width, 244};
    for (const int imeWidth : {0, 26}) {
        const Rect face{input.left + 5, input.top + 5, input.right - 5 - imeWidth, input.bottom - 5};
        const Rect text{face.left + 4, face.top + 4, face.right - 4, face.bottom - 4};
        const auto layout = chatInputLayout(view, input, face, text);
        const auto& button = layout.button;
        assert(button.right == face.right);
        assert(button.top - input.top == input.bottom - button.bottom);
        assert(button.right - button.left == 34 && button.bottom - button.top == 34);
        assert(layout.textRight > text.left && layout.textRight == button.left - 4);
        assert(layout.textRight < text.right);

        auto narrowText = text;
        narrowText.right = text.left + 100;
        assert(chatInputLayout(view, input, face, narrowText).textRight == narrowText.right);
        auto clippedView = view;
        clippedView.right = button.right - 1;
        const auto clipped = chatInputLayout(clippedView, input, face, text);
        assert(clipped.button.right == 0 && clipped.textRight == text.right);
    }

    const auto pill = timestampPill(fontHeight + 1);
    const float ratio = pill.textHeight / fontHeight;
    assert(ratio >= .90f && ratio <= .95f);
    assert(pill.height > pill.textHeight && pill.height == fontHeight);
    assert(pill.width(40) == 48 && pill.width(48) == 55);
}

int main()
{
    testChatLayout({0, 0, 1280, 1024}, 16);
    testChatLayout({0, 0, 1920, 1080}, 20);

    assert(std::size(emojiNames) == 130);
    assert(emojiIndex("thumbsup") == emojiIndex("+1"));
    assert(emojiIndex("this-is-not-an-emoji") == -1);
    std::string output;
    uint32_t finalColor = 0;
    int count = 0;
    const ChatLine emojis("Hi {aAbBcC}:fire::joy: :missing: {xxyyzz}", 0xff123456, "fire");
    assert(emojis.decorated() && emojis.hasEmoji());
    emojis.runs(
        [&](std::string_view text, uint32_t color) {
            assert(color != mentionColor);
            output += text;
            finalColor = color;
        },
        [&](int index) {
            ++count;
            output += '[';
            output += emojiNames[index];
            output += ']';
        });
    assert(output == "Hi [fire][joy] :missing: {xxyyzz}");
    assert(finalColor == 0xffaabbcc && count == 2);

    const ChatLine mentions("hey @{FF8040}PlAy{AABBCC}Er_[1]! player_[1]2 and otherplayer_[1]", 0xffffffff, "player_[1]");
    assert(mentions.decorated() && !mentions.hasEmoji());
    output.clear();
    mentions.runs([&](std::string_view text, uint32_t color) {
        if (color == mentionColor) {
            assert(text == "PlAyEr_[1]");
            output += text;
        }
        if (text.front() == '!')
            assert(color == 0xffaabbcc);
    }, [](int) { assert(false); });
    assert(output == "PlAyEr_[1]");
    assert(!ChatLine("welcome {FF8040}", 0xffffffff, "").decorated());
    assert(!ChatLine("player_[1]2 and otherplayer_[1]", 0xffffffff, "player_[1]").decorated());

    using saol::ChatSettings;
    constexpr auto defaults = ChatSettings::unpack(ChatSettings{}.packed());
    static_assert(defaults.enabled && defaults.backgroundWhileTyping && !defaults.timestamps);
    constexpr auto custom = ChatSettings::unpack(ChatSettings{false, true, false}.packed());
    static_assert(!custom.enabled && !custom.backgroundWhileTyping && custom.timestamps);
    constexpr auto legacy = ChatSettings::unpack((24 << 8) | 6);
    static_assert(!legacy.enabled && legacy.backgroundWhileTyping && legacy.timestamps);
    constexpr auto previous = ChatSettings::unpack((1 << 16) | 9);
    static_assert(previous.enabled && previous.backgroundWhileTyping && !previous.timestamps);
}

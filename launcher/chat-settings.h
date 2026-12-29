#pragma once

namespace saol {

struct ChatSettings {
    bool enabled = true;
    bool timestamps = false;
    bool backgroundWhileTyping = true;

    constexpr unsigned packed() const
    {
        return typingBackgroundSaved | (backgroundWhileTyping ? 4 : 0) | (timestamps ? 2 : 0) | (enabled ? 1 : 0);
    }

    static constexpr ChatSettings unpack(unsigned value)
    {
        const bool current = (value & typingBackgroundSaved) != 0;
        return {(value & 1) != 0, (value & 2) != 0, !current || (value & 4)};
    }

private:
    static constexpr unsigned typingBackgroundSaved = 1 << 17;
};

}

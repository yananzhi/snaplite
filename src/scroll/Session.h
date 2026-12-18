#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace snap::scroll {

using Pixel = std::uint32_t; // top-down BGRA

struct Image {
    int width = 0;
    int height = 0;
    std::vector<Pixel> pixels;
};

struct Bands {
    int top = 0;
    int bottom = 0;
};

struct Alignment {
    int left = 0;
    int right = 0;
    std::optional<Bands> fixed;
    bool trimFixed = false;
};

enum class Status {
    Waiting, Started, Unchanged, Appended, Backward, Uncertain, Limit, Invalid
};

struct Match {
    int dy = 0;
    double confidence = 0;
    Bands fixed;
};

class Session {
public:
    // With no explicit calibration the matcher infers the stationary borders.
    explicit Session(std::optional<Bands> fixed = {}, int maxHeight = 30000)
        : alignment_{0, 0, fixed}, maxHeight_(maxHeight) {}

    // Rows are tightly packed. No pointer is retained after the call.
    Status sample(const Pixel* bgra, int width, int height, std::int64_t ms);
    Status pushStable(const Pixel* bgra, int width, int height);
    void realign();
    // Cropping is a reversible view of the original tiles, even after undo.
    bool configure(Alignment bounds, int width, int height);
    Alignment alignment() const { return alignment_; }
    bool canUndo() const { return !undo_.empty(); }
    bool undo();

    Match lastMatch() const { return match_; }
    int width() const { return rows_ ? width_ - alignment_.left - alignment_.right : 0; }
    int height() const;
    Image image() const;
    Image thumbnail(int maxWidth, int maxHeight) const;

private:
    static constexpr int tileHeight = 1024;
    Alignment alignment_;
    int maxHeight_;
    Match match_;
    int width_ = 0;
    int viewport_ = 0;
    int rows_ = 0;
    std::vector<std::vector<Pixel>> tiles_;
    std::vector<Pixel> last_;
    std::vector<Pixel> undo_;
    std::vector<Pixel> previousFooter_;
    int undoRows_ = 0;
    int undoFooter_ = 0;

    std::vector<Pixel> pending_;
    std::vector<Pixel> bridge_;
    int pendingWidth_ = 0;
    std::int64_t since_ = 0;
    std::int64_t movingSince_ = 0;
    bool evaluated_ = false;
    Status resting_ = Status::Unchanged;

    bool valid(const Pixel* bgra, int width, int height) const;
    Status append(const Pixel* data, int via = 0);
    Status recover(const Pixel* data);
    void writeTail(int firstRow, const Pixel* source, int count);
    const Pixel* row(int y) const;
    const Pixel* outputRow(int y) const;
};

} // namespace snap::scroll

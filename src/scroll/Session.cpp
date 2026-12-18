#include "scroll/Session.h"
#include "scroll/Matcher.h"

#include <algorithm>

namespace snap::scroll {
namespace {
constexpr int maxPixels = 48'000'000;
constexpr int maxRows = 30'000;
constexpr int stableMs = 60;
constexpr int bridgeMs = 400;

bool fits(const Alignment& bounds, int w, int h) {
    if (w < 32 || h < 96 || h > maxRows || w > maxPixels / h) return false;
    if (bounds.left < 0 || bounds.right < 0 || bounds.left > w - 32 ||
        bounds.right > w - 32 - bounds.left) return false;
    if (!bounds.fixed) return !bounds.trimFixed;
    const auto [top, bottom] = *bounds.fixed;
    return top >= 0 && bottom >= 0 && top <= h - 65 && bottom <= h - 65 - top;
}
}

bool Session::valid(const Pixel* data, int w, int h) const {
    return data && fits(alignment_, w, h) && (!width_ || (w == width_ && h == viewport_));
}

bool Session::configure(Alignment bounds, int w, int h) {
    if (!fits(bounds, w, h) || (width_ && (width_ != w || viewport_ != h))) return false;
    alignment_ = bounds;
    realign();
    return true;
}

Status Session::sample(const Pixel* data, int w, int h, std::int64_t ms) {
    if (!valid(data, w, h) || ms < 0 || ms < since_) return Status::Invalid;
    const auto size = static_cast<std::size_t>(w) * h;
    if (!pending_.empty() && (pendingWidth_ != w || pending_.size() != size))
        return Status::Invalid;

    if (!pending_.empty() && similar(data, pending_.data(), w, h, alignment_)) {
        if (evaluated_) return resting_;
        if (ms - since_ < stableMs) return Status::Waiting;
        evaluated_ = true;
        auto state = pushStable(data, w, h);
        if (state == Status::Uncertain && !bridge_.empty()) state = recover(data);
        bridge_.clear();
        resting_ = (state == Status::Started || state == Status::Appended)
            ? Status::Unchanged : state;
        return state;
    }

    // Retain an intermediate view during inertia but don't publish it. The
    // motion may still reverse, or a later frame may have no trusted overlap.
    if (pending_.empty() || evaluated_) {
        movingSince_ = ms;
    } else if (rows_ && bridge_.empty() && ms - movingSince_ >= bridgeMs) {
        bridge_.swap(pending_);
    }
    pending_.assign(data, data + size);
    pendingWidth_ = w;
    since_ = ms;
    evaluated_ = false;
    return Status::Waiting;
}

Status Session::pushStable(const Pixel* data, int w, int h) {
    match_ = {};
    if (!valid(data, w, h)) return Status::Invalid;
    if (!rows_) {
        width_ = w;
        viewport_ = h;
        last_.assign(data, data + w * h);
        writeTail(0, data, h);
        return Status::Started;
    }
    if (similar(last_.data(), data, w, h, alignment_)) return Status::Unchanged;
    match_ = align(last_.data(), data, w, h, alignment_);
    if (match_.dy < 0) return Status::Backward;
    if (!match_.dy) return Status::Uncertain;
    return append(data);
}

Status Session::recover(const Pixel* data) {
    const auto first = align(last_.data(), bridge_.data(), width_, viewport_, alignment_);
    if (first.dy <= 0) return Status::Uncertain;
    const auto second = align(bridge_.data(), data, width_, viewport_, alignment_);
    if (second.dy <= 0 || first.fixed.bottom != second.fixed.bottom) return Status::Uncertain;
    match_ = {first.dy + second.dy, std::min(first.confidence, second.confidence), second.fixed};
    return append(data, first.dy);
}

Status Session::append(const Pixel* data, int via) {
    const int w = width_, h = viewport_;
    if (rows_ + match_.dy > std::min(maxRows, maxPixels / w) ||
        height() + match_.dy > maxHeight_) return Status::Limit;

    // Replace the old footer with the newly revealed strip and the latest
    // footer. The header at row zero is never copied again.
    undoRows_ = rows_;
    undoFooter_ = match_.fixed.bottom;
    // A changed border can now span parts of two earlier tiles. Save exactly
    // what will be replaced, including any previous overlays in that strip.
    previousFooter_.resize(size_t(undoFooter_) * width_);
    for (int y = 0; y < undoFooter_; ++y)
        std::copy_n(row(rows_ - undoFooter_ + y), width_, previousFooter_.data() + y * width_);
    const int start = rows_ - undoFooter_;
    if (via) writeTail(start, bridge_.data() + (h - undoFooter_ - via) * w, via);
    const int count = match_.dy - via + undoFooter_;
    writeTail(start + via, data + (h - count) * w, count);
    undo_.swap(last_);
    last_.assign(data, data + w * h);
    return Status::Appended;
}

void Session::realign() {
    pending_.clear();
    bridge_.clear();
    since_ = 0;
    evaluated_ = false;
}

bool Session::undo() {
    if (!canUndo()) return false;
    bridge_.clear();
    undo_.swap(last_);
    undo_.clear();
    writeTail(undoRows_ - undoFooter_, previousFooter_.data(), undoFooter_);
    // Do not immediately recommit the same stationary viewport after undo.
    evaluated_ = true;
    resting_ = Status::Unchanged;
    match_ = {};
    return true;
}

void Session::writeTail(int firstRow, const Pixel* source, int count) {
    const int end = firstRow + count;
    tiles_.resize((end + tileHeight - 1) / tileHeight);
    for (int y = firstRow; y < end;) {
        const int local = y % tileHeight;
        const int length = std::min(tileHeight - local, end - y);
        auto& tile = tiles_[y / tileHeight];
        tile.resize((local + length) * width_);
        std::copy_n(source, length * width_, tile.data() + local * width_);
        source += length * width_;
        y += length;
    }
    rows_ = end;
}

const Pixel* Session::row(int y) const {
    return tiles_[y / tileHeight].data() + (y % tileHeight) * width_;
}

int Session::height() const {
    if (!rows_ || !alignment_.trimFixed) return rows_;
    return rows_ - alignment_.fixed->top - alignment_.fixed->bottom;
}

const Pixel* Session::outputRow(int y) const {
    return row(y + (alignment_.trimFixed ? alignment_.fixed->top : 0)) + alignment_.left;
}

Image Session::image() const {
    Image result{width(), height(), {}};
    result.pixels.resize(result.width * result.height);
    for (int y = 0; y < result.height; ++y)
        std::copy_n(outputRow(y), result.width, result.pixels.data() + y * result.width);
    return result;
}

Image Session::thumbnail(int maxWidth, int maxHeight) const {
    if (!rows_ || maxWidth < 1 || maxHeight < 1) return {};
    const int w = width(), h = height();
    const double scale = std::min({1., double(maxWidth) / w, double(maxHeight) / h});
    Image result{std::max(1, int(w * scale)), std::max(1, int(h * scale)), {}};
    result.pixels.resize(result.width * result.height);
    // Average each source cell. Nearest-neighbour sampling made entire text
    // lines blink in and out as the page grew and the sampling grid changed.
    // Walk tiles directly, without a second full-size copy of the document.
    for (int y = 0; y < result.height; ++y) {
        const int top = y * h / result.height, bottom = (y + 1) * h / result.height;
        auto* out = result.pixels.data() + y * result.width;
        if (result.width == w && bottom == top + 1) {
            std::copy_n(outputRow(top), w, out);
            continue;
        }
        int left = 0;
        for (int x = 0; x < result.width; ++x) {
            const int right = int(std::int64_t(x + 1) * w / result.width);
            const int count = (right - left) * (bottom - top);
            std::uint64_t r = count / 2, g = count / 2, b = count / 2;
            for (int sy = top; sy < bottom; ++sy) {
                const Pixel* src = outputRow(sy);
                for (int sx = left; sx < right; ++sx) {
                    const Pixel p = src[sx];
                    r += (p >> 16) & 255;
                    g += (p >> 8) & 255;
                    b += p & 255;
                }
            }
            out[x] = 0xff000000u | Pixel(r / count << 16) | Pixel(g / count << 8) | Pixel(b / count);
            left = right;
        }
    }
    return result;
}

} // namespace snap::scroll

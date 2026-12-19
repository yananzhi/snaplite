#include "Capture.h"
#include "Panel.h"
#include "platform/AtomicFile.h"
#include <commdlg.h>
#include <psapi.h>
#include <stdexcept>

namespace snap::live {
namespace {
bool save(HWND parent, const WebPData& data) {
    wchar_t path[32768] = L"SnapLite.webp";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = parent;
    dialog.lpstrFilter = L"WebP 图片 (*.webp)\0*.webp\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrDefExt = L"webp";
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_DONTADDTORECENT;
    if (!GetSaveFileNameW(&dialog)) return false;
    try {
        output::saveBytes(path, data.bytes, data.size);
        return true;
    } catch (const std::exception&) {
        MessageBoxW(parent, L"写入失败，请选择其他文件夹或释放磁盘空间后重试。", L"SnapLite", MB_OK | MB_ICONWARNING);
        return false;
    }
}

uint64_t privateBytes() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    return GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                sizeof(counters)) ? counters.PrivateUsage : 0;
}

bool capture(const SnapLiveOptions& options, const Settings& settings, record::Dimensions size,
             record::Recorder& writer, std::wstring& reason, bool& dismissed) {
    const auto limit = record::commitLimit(privateBytes(), size);
    Capture source(options.selection, size);
    const int seconds = std::clamp(settings.maxSeconds, 1, 120);
    const int countdown = std::clamp(settings.countdown, 0, 10);
    const int fps = std::clamp(settings.fps, 1, 30);
    Panel bar({options.selection, 388, 58, true}, settings.theme == 2);
    bar.add(StatusLine, L"准备录制", 16, 12, 136, 34);
    bar.add(Pause, L"暂停", 154, 12, 72, 34);
    bar.add(Cancel, L"取消", 234, 12, 62, 34);
    bar.add(Stop, L"停止", 304, 12, 72, 34);
    EnableWindow(bar.item(Pause), FALSE);
    EnableWindow(bar.item(Stop), FALSE);
    bar.show();
    record::Timeline clock(seconds * 1000);
    int64_t next = timeMs() + countdown * 1000;
    int64_t resumed = 0;
    bool paused = false, running = false, stopping = false;
    for (;;) {
        const auto before = timeMs();
        if (!running && before < next)
            bar.text(StatusLine, std::to_wstring((next - before + 999) / 1000) + L" 秒后开始");
        const DWORD wait = paused || stopping ? 50 : before < next ? std::min<DWORD>(100, DWORD(next - before)) : 0;
        const Command key = bar.poll(options.activate, wait, stopping ? nullptr : options.stopRecording);
        const auto now = timeMs();
        if (key == Dismiss) { dismissed = true; return false; }
        if (!stopping && (key == Cancel || (!running && key == Stop))) return false;
        if (writer.done) {
            if (writer.failed) throw std::runtime_error("WebP encoder");
            return true;
        }
        if (stopping) continue;
        if (running && key == Pause) {
            paused = !paused;
            if (paused) clock.pause(now);
            else {
                clock.resume(now);
                resumed = now;
                next = now;
            }
            bar.text(Pause, paused ? L"继续" : L"暂停");
        }
        const int ms = clock.at(now);
        bool stop = key == Stop || key == Interrupted || ms >= seconds * 1000;
        if (key == Interrupted) reason = L"采集中断";
        if (running && !stop && privateBytes() >= limit) {
            reason = L"内存保护，提前停止";
            stop = true;
        }
        if (!paused && !stop && now >= next) {
            const Surface* frame = source.grab(settings.cursor);
            if (source.pending()) {
                next = now + 16;
                continue;
            }
            if (!frame) {
                reason = L"采集中断";
                stop = true;
            } else {
                const auto captured = source.timestamp();
                if (!running) {
                    running = true;
                    clock.start(captured);
                    EnableWindow(bar.item(Pause), TRUE);
                    EnableWindow(bar.item(Stop), TRUE);
                }
                if (captured >= resumed && clock.at(captured) < seconds * 1000)
                    writer.submit({clock.at(captured), {frame->bits, frame->bits + frame->count()}});
                const auto step = 1000 / fps;
                next = next + step > now ? next + step : now + step;
            }
        }
        if (stop) {
            if (!running) throw std::runtime_error("No frames");
            writer.stop(ms);
            stopping = true;
            EnableWindow(bar.item(Pause), FALSE);
            EnableWindow(bar.item(Stop), FALSE);
            EnableWindow(bar.item(Cancel), FALSE);
            bar.text(StatusLine, L"正在生成 WebP…");
        } else if (running) {
            const auto number = std::to_wstring(ms / 1000) + L"." + std::to_wstring(ms / 100 % 10);
            if (paused) bar.text(StatusLine, L"暂停  " + number + L" 秒");
            else if (ms >= (seconds - 3) * 1000) bar.text(StatusLine, std::to_wstring(seconds - ms / 1000) + L" 秒后自动停止");
            else bar.text(StatusLine, L"● " + number + L" / " + std::to_wstring(seconds) + L" 秒");
        }
    }
}

Command preview(const SnapLiveOptions& options, const record::Recorder& writer, std::wstring reason, bool saved) {
    record::Player player(writer.output);
    const bool still = player.info.frame_count == 1;
    Panel panel({options.selection, 564, 418, false}, options.settings && options.settings->theme == 2);
    const auto width = player.info.canvas_width, height = player.info.canvas_height;
    const auto kb = (writer.output.data.size + 1023) / 1024;
    const auto summary = std::to_wstring(width) + L" × " + std::to_wstring(height) + L"    " +
        std::to_wstring(kb) + L" KiB    " + (still ? L"静态 WebP" :
        std::to_wstring(player.duration) + L" 毫秒    丢帧 " + std::to_wstring(writer.dropped));
    panel.add(TitleLine, L"录制预览", 16, 8, 80, 32);
    panel.add(StatusLine, summary.c_str(), 104, 8, 444, 32);
    if (kb > 65536 && reason.empty()) reason = L"超过 64 MiB，建议缩短录制";
    if (reason.empty()) reason = saved ? L"已保存 WebP" : L"尚未保存";
    panel.add(InfoLine, reason.c_str(), 16, 366, 222, 36);
    panel.add(Cancel, saved ? L"完成" : L"返回", 244, 366, 78, 36);
    panel.add(Again, L"重录", 330, 366, 82, 36);
    panel.add(Save, L"另存 WebP", 420, 366, 128, 36);
    panel.preview(16, 48, 532, 304, player.pixels(0), width, height);
    panel.show();
    const ULONGLONG start = GetTickCount64();
    ULONGLONG refresh = still ? MAXULONGLONG : start + player.frameEndMs();
    for (;;) {
        const auto now = GetTickCount64();
        if (now >= refresh) {
            const int ms = static_cast<int>((now - start) % player.duration);
            panel.preview(16, 48, 532, 304, player.pixels(ms), width, height);
            refresh = now + (player.frameEndMs() - ms);
        }
        const Command key = panel.poll(options.activate, still ? INFINITE : DWORD(refresh - now));
        if (key == Dismiss) return Dismiss;
        if (key == Cancel || key == Interrupted || key == Again) return key;
        if (key == Save && save(panel.hwnd(), writer.output.data)) return Save;
    }
}
} // namespace

int recordSession(const SnapLiveOptions& options) {
    const auto& r = options.selection;
    const Settings settings = options.settings ? *options.settings : Settings{};
    const auto size = record::fit(r.right - r.left, r.bottom - r.top,
                                 settings.maxSide > 0 ? std::min(settings.maxSide, 16383) : 16383);
    for (;;) {
        std::wstring reason;
        bool dismissed = false;
        record::Recorder writer(size, settings.recordLossless, settings.recordQuality);
        if (!capture(options, settings, size, writer, reason, dismissed))
            return dismissed ? SNAP_EXIT : SNAP_RETURN;
        bool saved = false;
        if (settings.recordSave && options.saveRecording) {
            const auto& data = writer.output.data;
            try {
                saved = options.saveRecording(options.context, data.bytes, data.size, size.width, size.height);
            } catch (const std::exception&) {
                saved = false;
            }
            if (saved && !settings.recordPreview) return SNAP_WEBP_SAVED;
            if (!saved) reason = L"保存失败，请另选位置";
        }
        const auto key = preview(options, writer, reason, saved);
        if (key == Dismiss) return SNAP_EXIT;
        if (key == Again) continue;
        return saved || key == Save ? SNAP_WEBP_SAVED : SNAP_RETURN;
    }
}
} // namespace snap::live

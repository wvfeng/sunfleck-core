#include <sunfleck/ui.h>

#ifdef _WIN32
#include "utf8_text.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winspool.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <filesystem>
#include <vector>

namespace {
namespace fs = std::filesystem;
constexpr wchar_t pdf_queue[] = L"Microsoft Print to PDF";

bool same(const wchar_t* first, const wchar_t* second)
{
    return first && CompareStringOrdinal(first, -1, second, -1, TRUE) == CSTR_EQUAL;
}

// A queue can be renamed. Check the actual driver as well as the requested
// name, and never use the default printer or an interactive file prompt.
ui_result check_queue(std::wstring& name, bool to_file)
{
    struct Printer {
        HANDLE handle = nullptr;
        ~Printer() { if (handle) ClosePrinter(handle); }
    } printer;
    if (!OpenPrinterW(name.data(), &printer.handle, nullptr)) return UI_ERROR_PLATFORM;
    DWORD size = 0;
    GetPrinterW(printer.handle, 2, nullptr, 0, &size);
    if (size < sizeof(PRINTER_INFO_2W)) return UI_ERROR_PLATFORM;
    std::vector<BYTE> buffer(size);
    if (!GetPrinterW(printer.handle, 2, buffer.data(), size, &size)) return UI_ERROR_PLATFORM;
    const auto& info = *reinterpret_cast<const PRINTER_INFO_2W*>(buffer.data());
    const bool pdf = same(info.pDriverName, pdf_queue);
    const bool file_port = same(info.pPortName, L"PORTPROMPT:") || same(info.pPortName, L"FILE:");
    if (same(name.c_str(), pdf_queue) && (!pdf || !file_port)) return UI_ERROR_INVALID_STATE;
    if (!to_file && (pdf || file_port)) return UI_ERROR_INVALID_ARGUMENT;
    return UI_OK;
}

// Give the driver a private, previously unused name on the same volume.
// Only publish a completed job, without replacing a racing caller's file.
struct Output {
    fs::path target, directory, staged;
    bool created = false;

    ui_result prepare(const char* path)
    {
        target = fs::path(utf8_text::decode(path));
        if (!target.is_absolute() || !target.has_filename() || target.native().starts_with(LR"(\\?\)") ||
            target.native().starts_with(LR"(\\.\)") || target.relative_path().native().find(L':') != std::wstring::npos)
            return UI_ERROR_INVALID_ARGUMENT;
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) return UI_ERROR_INVALID_ARGUMENT;
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return UI_ERROR_PLATFORM;
        const auto prefix = L".sunfleck-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        for (unsigned i = 0; i < 16; ++i) {
            directory = target.parent_path() / (prefix + L"-" + std::to_wstring(i));
            staged = directory / (L"document" + target.extension().wstring());
            if (staged.native().size() >= MAX_PATH) return UI_ERROR_INVALID_ARGUMENT;
            if (CreateDirectoryW(directory.c_str(), nullptr)) {
                created = true;
                return UI_OK;
            }
            if (GetLastError() != ERROR_ALREADY_EXISTS) return UI_ERROR_PLATFORM;
        }
        return UI_ERROR_PLATFORM;
    }

    ui_result publish() const
    {
        // EndDoc can return while the spooler still owns the output file.
        const auto start = GetTickCount64();
        do {
            auto file = CreateFileW(staged.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER size{};
                const auto ready = GetFileSizeEx(file, &size) && size.QuadPart > 0;
                CloseHandle(file);
                if (ready) return MoveFileExW(staged.c_str(), target.c_str(), 0) ? UI_OK : UI_ERROR_PLATFORM;
            }
            Sleep(40);
        } while (GetTickCount64() - start < 30000);
        return UI_TIMEOUT;
    }

    ~Output()
    {
        if (created) {
            DeleteFileW(staged.c_str());
            RemoveDirectoryW(directory.c_str());
        }
    }
};

struct Job {
    HDC dc;
    bool started = false;
    ~Job()
    {
        if (started) AbortDoc(dc);
        if (dc) DeleteDC(dc);
    }
};

ui_result submit(const ui_document_pages* pages, const wchar_t* queue, const wchar_t* title, const wchar_t* output,
                 uint32_t start, uint32_t count, int width, int height)
{
    Job job{CreateDCW(L"WINSPOOL", queue, nullptr, nullptr)};
    if (!job.dc) return UI_ERROR_PLATFORM;
    const auto dc = job.dc;
    const int w = GetDeviceCaps(dc, HORZRES), h = GetDeviceCaps(dc, VERTRES);
    const int dx = GetDeviceCaps(dc, LOGPIXELSX), dy = GetDeviceCaps(dc, LOGPIXELSY);
    if (w <= 0 || h <= 0 || dx <= 0 || dy <= 0) return UI_ERROR_PLATFORM;
    // The printer DC origin is the printable area. Fit in physical units
    // even when the printer has different horizontal and vertical DPI.
    const double scale = std::min(double(w) / dx / width, double(h) / dy / height);
    const int dw = std::clamp(int(std::lround(width * scale * dx)), 1, w);
    const int dh = std::clamp(int(std::lround(height * scale * dy)), 1, h);
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = width;
    bitmap.bmiHeader.biHeight = -height; // top-down
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> pixels(size_t(width) * height * 4);
    DOCINFOW doc{};
    doc.cbSize = sizeof(doc);
    doc.lpszDocName = title;
    doc.lpszOutput = output;
    for (uint32_t i = 0; i < count; ++i) {
        const auto status = ui_document_pages_render(pages, start + i, pixels.data(), pixels.size());
        if (status != UI_OK) return status;
        // Page snapshots are opaque, top-down RGBA. GDI expects BGRX.
        for (size_t p = 0; p < pixels.size(); p += 4) {
            std::swap(pixels[p], pixels[p + 2]);
            pixels[p + 3] = 0;
        }
        if (!job.started) {
            if (StartDocW(dc, &doc) <= 0) return UI_ERROR_PLATFORM;
            job.started = true;
        }
        if (StartPage(dc) <= 0) return UI_ERROR_PLATFORM;
        if (StretchDIBits(dc, (w - dw) / 2, (h - dh) / 2, dw, dh, 0, 0, width, height,
                         pixels.data(), &bitmap, DIB_RGB_COLORS, SRCCOPY) <= 0) return UI_ERROR_PLATFORM;
        if (EndPage(dc) <= 0) return UI_ERROR_PLATFORM;
    }
    if (EndDoc(dc) <= 0) return UI_ERROR_PLATFORM;
    job.started = false;
    return UI_OK;
}
}
#endif

ui_result ui_document_pages_print(const ui_document_pages* pages, const char* printer, const char* title,
                                  const char* output_path, uint32_t start, uint32_t count)
{
    if (!pages || !printer || !*printer || !title || !*title || (output_path && !*output_path) || !count)
        return UI_ERROR_INVALID_ARGUMENT;
    uint32_t total = 0, width = 0, height = 0;
    if (auto rc = ui_document_pages_info(pages, &total, &width, &height); rc != UI_OK) return rc;
    if (start >= total || count > total - start) return UI_ERROR_INVALID_ARGUMENT;
#ifdef _WIN32
    try {
        if (!width || !height || width > INT_MAX || height > INT_MAX || SIZE_MAX / width / 4 < height)
            return UI_ERROR_INVALID_ARGUMENT;
        auto name = utf8_text::decode(printer);
        auto label = utf8_text::decode(title);
        if (!output_path && same(name.c_str(), pdf_queue)) return UI_ERROR_INVALID_ARGUMENT;
        Output file;
        if (output_path) {
            if (auto rc = file.prepare(output_path); rc != UI_OK) return rc;
        }
        if (auto rc = check_queue(name, output_path != nullptr); rc != UI_OK) return rc;
        const auto result = submit(pages, name.c_str(), label.c_str(), output_path ? file.staged.c_str() : nullptr,
                                   start, count, int(width), int(height));
        return result == UI_OK && output_path ? file.publish() : result;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (...) { return UI_ERROR_PLATFORM; }
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}

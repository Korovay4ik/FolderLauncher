#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propkey.h>
#include <shlwapi.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <wtsapi32.h>
#include <oledb.h>
#include <oledberr.h>
#include <msdasc.h>
#include <d2d1.h>
#include <dwrite.h>
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace Gdiplus;
using json = nlohmann::json;

// В MinGW нет символа IID_IDWriteFactory, объявляем сами.
static const GUID kDWriteFactoryIID = { 0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 } };

// ---------------------------------------------------------------------------
// Константы дизайна (в DIP, умножаются на DPI)
// ---------------------------------------------------------------------------
static const wchar_t* kClassName = L"FolderLauncherNative";
static const wchar_t* kWindowTitle = L"FolderLauncher";
#define IDI_APP 101
static const int WM_APP_TRAY = WM_APP + 1;
static const int WM_APP_SHOW = WM_APP + 2;
static const int WM_APP_WINKEY = WM_APP + 3;
static const UINT_PTR TIMER_UI = 1;
static const UINT_PTR TIMER_DRAG = 2;
static const int HOTKEY_ID = 0x4C32;

// ---------------------------------------------------------------------------
// Мелкие утилиты
// ---------------------------------------------------------------------------
static std::wstring Widen(const std::string& s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

static std::string Narrow(const std::wstring& s)
{
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

static std::wstring Lower(std::wstring s)
{
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

static bool Contains(const std::wstring& haystack, const std::wstring& needle)
{
    return Lower(haystack).find(Lower(needle)) != std::wstring::npos;
}

static bool FileExists(const std::wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool DirExists(const std::wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring Join(const std::wstring& a, const std::wstring& b)
{
    if (a.empty()) return b;
    std::wstring r = a;
    if (r.back() != L'\\') r += L'\\';
    return r + b;
}

static std::wstring AppDataDir()
{
    wchar_t buf[MAX_PATH]{};
    GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    return buf;
}

static std::wstring ExePath()
{
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

static std::wstring FileNameOf(const std::wstring& path)
{
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

static std::wstring StemOf(const std::wstring& path)
{
    std::wstring f = FileNameOf(path);
    size_t p = f.find_last_of(L'.');
    return p == std::wstring::npos ? f : f.substr(0, p);
}

static std::wstring ExtensionOf(const std::wstring& path)
{
    std::wstring f = FileNameOf(path);
    size_t p = f.find_last_of(L'.');
    return p == std::wstring::npos ? L"" : Lower(f.substr(p));
}

static std::wstring DirOf(const std::wstring& path)
{
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"" : path.substr(0, p);
}

static std::wstring ReadTextFile(const std::wstring& path)
{
    std::ifstream f(Narrow(path), std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return Widen(s);
}

static bool WriteTextFile(const std::wstring& path, const std::string& text)
{
    std::ofstream f(Narrow(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(text.data(), (std::streamsize)text.size());
    return f.good();
}

static std::wstring ResolveCommand(const std::wstring& command)
{
    if (command.empty()) return {};
    if (FileExists(command)) return command;
    wchar_t buf[MAX_PATH]{};
    if (SearchPathW(nullptr, command.c_str(), L".exe", MAX_PATH, buf, nullptr))
        return buf;
    return {};
}

static void AddRoundedRect(GraphicsPath& path, RectF r, float radius)
{
    float d = radius * 2.0f;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

static void FillRounded(Graphics& g, const RectF& r, float radius, const Color& color)
{
    GraphicsPath p;
    AddRoundedRect(p, r, radius);
    SolidBrush b(color);
    g.FillPath(&b, &p);
}

static void StrokeRounded(Graphics& g, const RectF& r, float radius, const Color& color, float width = 1.0f)
{
    GraphicsPath p;
    AddRoundedRect(p, r, radius);
    Pen pen(color, width);
    g.DrawPath(&pen, &p);
}

struct TextCommand
{
    std::wstring text;
    RectF rect;
    Color color;
    std::wstring family;
    float size = 12.0f;
    bool bold = false;
    bool italic = false;
    int align = 0;      // GDI+ StringAlignment
    int lineAlign = 1;  // GDI+ StringAlignmentCenter
    bool trim = true;
};

static std::vector<TextCommand> g_textCommands;

static void FillFontInfo(TextCommand& c, Font& font)
{
    WCHAR famName[LF_FACESIZE]{};
    FontFamily fam;
    if (font.GetFamily(&fam) == Ok)
        fam.GetFamilyName(famName);
    c.family = famName;
    c.size = font.GetSize();
    INT style = font.GetStyle();
    c.bold = (style & FontStyleBold) != 0;
    c.italic = (style & FontStyleItalic) != 0;
}

static void QueueText(const std::wstring& text, Font& font, const RectF& r, const Color& color,
                      int align, int lineAlign, bool trim)
{
    TextCommand c;
    c.text = text;
    c.rect = r;
    c.color = color;
    FillFontInfo(c, font);
    c.align = align;
    c.lineAlign = lineAlign;
    c.trim = trim;
    g_textCommands.push_back(std::move(c));
}

static void DrawText(Graphics& g, const std::wstring& text, Font& font, const RectF& r,
                     const Color& color, StringAlignment align = StringAlignmentNear,
                     bool trim = true, StringAlignment line = StringAlignmentCenter)
{
    QueueText(text, font, r, color, (int)align, (int)line, trim);
}

static void DrawGlyph(Graphics& g, const wchar_t* glyph, Font& font, const RectF& r, const Color& color)
{
    QueueText(glyph, font, r, color, (int)StringAlignmentCenter, (int)StringAlignmentCenter, false);
}

static float MeasureTextWidthDWrite(const std::wstring& text, Font& font);

static float MeasureTextWidth(const std::wstring& text, Font& font)
{
    float dw = MeasureTextWidthDWrite(text, font);
    if (dw >= 0.0f)
        return dw;

    static Bitmap scratch(1, 1, PixelFormat32bppPARGB);
    Graphics g(&scratch);
    StringFormat fmt;
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    fmt.SetAlignment(StringAlignmentNear);
    fmt.SetLineAlignment(StringAlignmentNear);
    fmt.SetHotkeyPrefix(HotkeyPrefixNone);
    RectF bounds;
    g.MeasureString(text.c_str(), (INT)text.size(), &font, RectF(0, 0, 5000, 100), &fmt, &bounds);
    return bounds.Width;
}

static std::vector<std::wstring> WrapText(const std::wstring& text, Font& font, float maxWidth)
{
    std::vector<std::wstring> lines;
    std::wstring line;
    size_t i = 0;
    while (i < text.size())
    {
        size_t j = text.find(L' ', i);
        std::wstring word = text.substr(i, j == std::wstring::npos ? std::wstring::npos : j - i);
        std::wstring candidate = line.empty() ? word : line + L" " + word;
        if (!line.empty() && MeasureTextWidth(candidate, font) > maxWidth)
        {
            lines.push_back(line);
            line = word;
        }
        else
        {
            line = candidate;
        }
        if (j == std::wstring::npos) break;
        i = j + 1;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

// ---------------------------------------------------------------------------
// Модель
// ---------------------------------------------------------------------------
struct Item
{
    std::wstring type = L"app";
    std::wstring name;
    std::wstring path;
    std::wstring command;
    std::wstring args;
    std::wstring workDir;
    std::wstring target;
    std::wstring aumid;
    std::wstring iconPath;
    std::vector<Item> items;

    std::shared_ptr<Bitmap> icon;
    std::vector<std::shared_ptr<Bitmap>> preview;
    std::vector<std::shared_ptr<Bitmap>> previewSmall;

    bool pinned = false;
    int pinOrder = 0;
    unsigned long long uid = 0;
    bool IsFolder() const { return type == L"folder"; }
    bool CanElevate() const { return type == L"app" || type == L"command"; }
};

struct Config
{
    std::wstring hotkey = L"Alt+Space";
    std::wstring position = L"center";
    int iconSize = 62;
    int tileWidth = 126;
    int tileHeight = 124;
    int gridColumns = 0;
    int gridRows = 0;
    double customX = 0.5;
    double customY = 0.5;
    bool startWithWindows = false;
    bool autoUpdate = true;
    bool winKey = false;
    bool runAsAdmin = false;
    std::vector<Item> items;
};

static unsigned long long g_nextUid = 1;

static std::wstring JStr(const json& j, const char* key)
{
    if (!j.contains(key) || !j[key].is_string()) return {};
    return Widen(j[key].get<std::string>());
}

static Item ParseItem(const json& j)
{
    Item it;
    it.type = JStr(j, "type");
    if (it.type.empty()) it.type = L"app";
    it.name = JStr(j, "name");
    if (it.name.empty()) it.name = L"Без названия";
    it.path = JStr(j, "path");
    it.command = JStr(j, "command");
    it.args = JStr(j, "args");
    it.workDir = JStr(j, "workDir");
    it.target = JStr(j, "target");
    it.aumid = JStr(j, "aumid");
    it.iconPath = JStr(j, "icon");
    if (j.contains("pinned") && j["pinned"].is_boolean())
        it.pinned = j["pinned"].get<bool>();
    if (j.contains("pinOrder") && j["pinOrder"].is_number_integer())
        it.pinOrder = j["pinOrder"].get<int>();
    if (j.contains("items") && j["items"].is_array())
    {
        for (const auto& child : j["items"])
            it.items.push_back(ParseItem(child));
    }
    it.uid = g_nextUid++;
    return it;
}

static json SaveItem(const Item& it)
{
    json j;
    j["type"] = Narrow(it.type);
    j["name"] = Narrow(it.name);
    if (!it.path.empty()) j["path"] = Narrow(it.path);
    if (!it.command.empty()) j["command"] = Narrow(it.command);
    if (!it.args.empty()) j["args"] = Narrow(it.args);
    if (!it.workDir.empty()) j["workDir"] = Narrow(it.workDir);
    if (!it.target.empty()) j["target"] = Narrow(it.target);
    if (!it.aumid.empty()) j["aumid"] = Narrow(it.aumid);
    if (!it.iconPath.empty()) j["icon"] = Narrow(it.iconPath);
    if (it.pinned)
    {
        j["pinned"] = true;
        j["pinOrder"] = it.pinOrder;
    }
    if (!it.items.empty())
    {
        j["items"] = json::array();
        for (const auto& c : it.items)
            j["items"].push_back(SaveItem(c));
    }
    return j;
}

static Config ParseConfig(const std::wstring& text)
{
    Config cfg;
    try
    {
        json j = json::parse(Narrow(text));
        cfg.hotkey = JStr(j, "hotkey");
        if (cfg.hotkey.empty()) cfg.hotkey = L"Alt+Space";
        cfg.position = JStr(j, "position");
        if (cfg.position != L"center" && cfg.position != L"top" && cfg.position != L"bottom" &&
            cfg.position != L"left" && cfg.position != L"right" && cfg.position != L"custom")
            cfg.position = L"center";

        auto readInt = [&](const char* key, int fallback, int minimum, int maximum)
        {
            int value = fallback;
            if (j.contains(key) && j[key].is_number_integer())
                value = j[key].get<int>();
            return std::clamp(value, minimum, maximum);
        };
        cfg.iconSize = readInt("iconSize", 62, 32, 96);
        cfg.tileWidth = readInt("tileWidth", 126, 96, 200);
        cfg.tileHeight = readInt("tileHeight", 124, 96, 200);
        cfg.gridColumns = readInt("gridColumns", 0, 0, 32);
        cfg.gridRows = readInt("gridRows", 0, 0, 32);

        if (j.contains("customX") && j["customX"].is_number())
            cfg.customX = std::clamp(j["customX"].get<double>(), 0.0, 1.0);
        if (j.contains("customY") && j["customY"].is_number())
            cfg.customY = std::clamp(j["customY"].get<double>(), 0.0, 1.0);
        if (j.contains("startWithWindows") && j["startWithWindows"].is_boolean())
            cfg.startWithWindows = j["startWithWindows"].get<bool>();
        if (j.contains("autoUpdate") && j["autoUpdate"].is_boolean())
            cfg.autoUpdate = j["autoUpdate"].get<bool>();
        if (j.contains("winKey") && j["winKey"].is_boolean())
            cfg.winKey = j["winKey"].get<bool>();
        if (j.contains("runAsAdmin") && j["runAsAdmin"].is_boolean())
            cfg.runAsAdmin = j["runAsAdmin"].get<bool>();
        if (j.contains("items") && j["items"].is_array())
        {
            for (const auto& x : j["items"])
                cfg.items.push_back(ParseItem(x));
        }
    }
    catch (...)
    {
    }
    return cfg;
}

static Config DefaultConfig()
{
    Config c;
    c.hotkey = L"Alt+Space";
    Item explorer;
    explorer.type = L"app";
    explorer.name = L"Проводник";
    explorer.path = Join(std::wstring(L"C:\\Windows"), L"explorer.exe");
    c.items.push_back(explorer);

    Item ps;
    ps.type = L"command";
    ps.name = L"PowerShell";
    ps.command = L"powershell.exe";
    ps.args = L"-NoLogo";
    c.items.push_back(ps);
    return c;
}

static std::wstring ConfigDirectory()
{
    return Join(AppDataDir(), L"FolderLauncher");
}

static std::wstring ConfigPath()
{
    return Join(ConfigDirectory(), L"config.json");
}

static void SaveConfig(const Config& cfg)
{
    CreateDirectoryW(ConfigDirectory().c_str(), nullptr);
    json j;
    j["hotkey"] = Narrow(cfg.hotkey);
    j["position"] = Narrow(cfg.position);
    j["iconSize"] = cfg.iconSize;
    j["tileWidth"] = cfg.tileWidth;
    j["tileHeight"] = cfg.tileHeight;
    j["gridColumns"] = cfg.gridColumns;
    j["gridRows"] = cfg.gridRows;
    j["customX"] = cfg.customX;
    j["customY"] = cfg.customY;
    j["startWithWindows"] = cfg.startWithWindows;
    j["autoUpdate"] = cfg.autoUpdate;
    j["winKey"] = cfg.winKey;
    j["runAsAdmin"] = cfg.runAsAdmin;
    j["items"] = json::array();
    for (const auto& it : cfg.items)
        j["items"].push_back(SaveItem(it));
    WriteTextFile(ConfigPath(), j.dump(2));
}

static Config LoadConfig()
{
    CreateDirectoryW(ConfigDirectory().c_str(), nullptr);
    std::wstring path = ConfigPath();
    if (!FileExists(path))
    {
        Config fresh = DefaultConfig();
        SaveConfig(fresh);
        return fresh;
    }
    return ParseConfig(ReadTextFile(path));
}

// ---------------------------------------------------------------------------
// Иконки
// ---------------------------------------------------------------------------
static std::unordered_map<std::wstring, std::shared_ptr<Bitmap>> g_iconCache;
static std::shared_ptr<Bitmap> g_folderIcon;
static const GUID kIID_IImageList = { 0x46eb5926, 0x582e, 0x4017, { 0x9f, 0xdf, 0xe8, 0x99, 0x8d, 0xaa, 0x09, 0x50 } };

static Rect ContentBounds(Bitmap* bmp)
{
    Rect full(0, 0, (INT)bmp->GetWidth(), (INT)bmp->GetHeight());
    BitmapData data{};
    if (bmp->LockBits(&full, ImageLockModeRead, PixelFormat32bppARGB, &data) != Ok)
        return full;

    BYTE* base = (BYTE*)data.Scan0;
    INT stride = data.Stride;
    INT minX = full.Width, minY = full.Height, maxX = -1, maxY = -1;
    for (INT y = 0; y < full.Height; ++y)
    {
        BYTE* row = base + (size_t)y * stride;
        for (INT x = 0; x < full.Width; ++x)
        {
            if (row[x * 4 + 3] > 6)
            {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }
    bmp->UnlockBits(&data);

    if (maxX < minX || maxY < minY)
        return Rect(0, 0, 0, 0);

    minX = std::max(0, minX - 2);
    minY = std::max(0, minY - 2);
    maxX = std::min(full.Width - 1, maxX + 2);
    maxY = std::min(full.Height - 1, maxY + 2);
    return Rect(minX, minY, maxX - minX + 1, maxY - minY + 1);
}

static std::shared_ptr<Bitmap> ResizeIcon(Bitmap* src)
{
    if (!src) return nullptr;

    // Некоторые иконки шелл отдаёт как маленький рисунок в углу большого
    // холста (например WARP). Обрезаем прозрачные поля, чтобы иконка
    // занимала плитку целиком. Если рисунок и так большой, оставляем как есть.
    Rect bbox = ContentBounds(src);
    if (bbox.Width <= 0 || bbox.Height <= 0)
    {
        delete src;
        return nullptr;
    }

    float srcMax = (float)std::max(src->GetWidth(), src->GetHeight());
    float bboxMax = (float)std::max(bbox.Width, bbox.Height);
    if (bboxMax >= srcMax * 0.5f)
    {
        bbox = Rect(0, 0, (INT)src->GetWidth(), (INT)src->GetHeight());
    }

    auto dst = std::make_shared<Bitmap>(128, 128, PixelFormat32bppPARGB);
    Graphics g(dst.get());
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingMode(CompositingModeSourceOver);

    float bw = (float)bbox.Width;
    float bh = (float)bbox.Height;
    float k = std::min(128.0f / bw, 128.0f / bh);
    float dw = bw * k;
    float dh = bh * k;
    float dx = (128.0f - dw) / 2.0f;
    float dy = (128.0f - dh) / 2.0f;

    g.DrawImage(src, RectF(dx, dy, dw, dh), (REAL)bbox.X, (REAL)bbox.Y, bw, bh, UnitPixel);
    delete src;
    return dst;
}

// GDI+ Bitmap::FromHICON теряет альфа-канал, из-за чего прозрачный фон иконки
// становится чёрным квадратом. WIC умеет корректно конвертировать HICON
// (включая старые иконки с маской) в 32-битный premultiplied BGRA.
static Bitmap* IconToBitmap(HICON hIcon)
{
    if (!hIcon) return nullptr;

    IWICImagingFactory* factory = nullptr;
    IWICBitmap* wicBitmap = nullptr;
    IWICFormatConverter* converter = nullptr;
    Bitmap* result = nullptr;

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IWICImagingFactory, (void**)&factory)) && factory)
    {
        if (SUCCEEDED(factory->CreateBitmapFromHICON(hIcon, &wicBitmap)) && wicBitmap)
        {
            if (SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                SUCCEEDED(converter->Initialize(wicBitmap, GUID_WICPixelFormat32bppPBGRA,
                                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                                WICBitmapPaletteTypeCustom)))
            {
                UINT w = 0, h = 0;
                converter->GetSize(&w, &h);
                if (w > 0 && h > 0)
                {
                    std::vector<BYTE> pixels((size_t)w * h * 4, 0);
                    if (SUCCEEDED(converter->CopyPixels(nullptr, w * 4, (UINT)pixels.size(),
                                                        pixels.data())))
                    {
                        auto* bmp = new Bitmap((INT)w, (INT)h, PixelFormat32bppPARGB);
                        if (bmp->GetLastStatus() == Ok)
                        {
                            Rect rc(0, 0, (INT)w, (INT)h);
                            BitmapData data{};
                            if (bmp->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB,
                                              &data) == Ok)
                            {
                                for (UINT y = 0; y < h; ++y)
                                    memcpy((BYTE*)data.Scan0 + (size_t)y * data.Stride,
                                           pixels.data() + (size_t)y * w * 4, (size_t)w * 4);
                                bmp->UnlockBits(&data);
                                result = bmp;
                            }
                            else
                            {
                                delete bmp;
                            }
                        }
                        else
                        {
                            delete bmp;
                        }
                    }
                }
            }
        }
    }

    // Если WIC почему-то недоступен — грубый, но рабочий запасной путь.
    if (!result)
    {
        Bitmap* legacy = Bitmap::FromHICON(hIcon);
        if (legacy && legacy->GetLastStatus() == Ok)
            result = legacy;
        else
            delete legacy;
    }

    if (converter) converter->Release();
    if (wicBitmap) wicBitmap->Release();
    if (factory) factory->Release();
    return result;
}

static Bitmap* BitmapFromHBitmap(HBITMAP hBitmap)
{
    if (!hBitmap) return nullptr;

    IWICImagingFactory* factory = nullptr;
    IWICBitmap* wicBitmap = nullptr;
    IWICFormatConverter* converter = nullptr;
    Bitmap* result = nullptr;

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IWICImagingFactory, (void**)&factory)) && factory)
    {
        if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(hBitmap, nullptr, WICBitmapUseAlpha,
                                                       &wicBitmap)) &&
            wicBitmap)
        {
            if (SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                SUCCEEDED(converter->Initialize(wicBitmap, GUID_WICPixelFormat32bppPBGRA,
                                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                                WICBitmapPaletteTypeCustom)))
            {
                UINT w = 0, h = 0;
                converter->GetSize(&w, &h);
                if (w > 0 && h > 0)
                {
                    std::vector<BYTE> pixels((size_t)w * h * 4, 0);
                    if (SUCCEEDED(converter->CopyPixels(nullptr, w * 4, (UINT)pixels.size(),
                                                        pixels.data())))
                    {
                        auto* bmp = new Bitmap((INT)w, (INT)h, PixelFormat32bppPARGB);
                        if (bmp->GetLastStatus() == Ok)
                        {
                            Rect rc(0, 0, (INT)w, (INT)h);
                            BitmapData data{};
                            if (bmp->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppPARGB,
                                              &data) == Ok)
                            {
                                for (UINT y = 0; y < h; ++y)
                                    memcpy((BYTE*)data.Scan0 + (size_t)y * data.Stride,
                                           pixels.data() + (size_t)y * w * 4, (size_t)w * 4);
                                bmp->UnlockBits(&data);
                                result = bmp;
                            }
                            else
                            {
                                delete bmp;
                            }
                        }
                        else
                        {
                            delete bmp;
                        }
                    }
                }
            }
        }
    }

    if (converter) converter->Release();
    if (wicBitmap) wicBitmap->Release();
    if (factory) factory->Release();
    return result;
}

static std::shared_ptr<Bitmap> LoadShellIcon(const std::wstring& path)
{
    SHFILEINFOW sfi{};
    if (!SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX))
        return nullptr;

    HICON hIcon = nullptr;
    IImageList* list = nullptr;
    if (SUCCEEDED(SHGetImageList(SHIL_JUMBO, kIID_IImageList, (void**)&list)) && list)
    {
        list->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon);
        list->Release();
    }

    if (!hIcon)
    {
        SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON);
        hIcon = sfi.hIcon;
    }
    if (!hIcon) return nullptr;

    Bitmap* bmp = IconToBitmap(hIcon);
    DestroyIcon(hIcon);
    return ResizeIcon(bmp);
}

struct StoreAppEntry
{
    std::wstring name;
    std::wstring aumid;
};

static std::vector<StoreAppEntry> g_storeApps;
static bool g_storeAppsLoaded = false;

static std::vector<StoreAppEntry>& LoadStoreApps()
{
    if (g_storeAppsLoaded)
        return g_storeApps;
    g_storeAppsLoaded = true;

    IShellItem* folder = nullptr;
    if (FAILED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, IID_IShellItem,
                                           (void**)&folder)) ||
        !folder)
        return g_storeApps;

    IEnumShellItems* en = nullptr;
    if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_IEnumShellItems,
                                     (void**)&en)) ||
        !en)
    {
        folder->Release();
        return g_storeApps;
    }

    IShellItem* item = nullptr;
    while (en->Next(1, &item, nullptr) == S_OK && item)
    {
        std::wstring aumid;
        std::wstring name;

        IShellItem2* item2 = nullptr;
        if (SUCCEEDED(item->QueryInterface(IID_IShellItem2, (void**)&item2)) && item2)
        {
            LPWSTR id = nullptr;
            if (SUCCEEDED(item2->GetString(PKEY_AppUserModel_ID, &id)) && id)
            {
                aumid = id;
                CoTaskMemFree(id);
            }
            item2->Release();
        }

        LPWSTR disp = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &disp)) && disp)
        {
            name = disp;
            CoTaskMemFree(disp);
        }
        item->Release();

        if (!aumid.empty() && !name.empty())
            g_storeApps.push_back({ name, aumid });
    }

    en->Release();
    folder->Release();

    std::sort(g_storeApps.begin(), g_storeApps.end(),
              [](const StoreAppEntry& a, const StoreAppEntry& b)
              { return Lower(a.name) < Lower(b.name); });

    return g_storeApps;
}

static std::shared_ptr<Bitmap> LoadAumidIcon(const std::wstring& aumid)
{
    auto r = LoadShellIcon(L"shell:AppsFolder\\" + aumid);

    if (!r)
    {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName((L"shell:AppsFolder\\" + aumid).c_str(),
                                                  nullptr, IID_IShellItem, (void**)&item)) &&
            item)
        {
            IShellItemImageFactory* factory = nullptr;
            if (SUCCEEDED(item->QueryInterface(IID_IShellItemImageFactory, (void**)&factory)) &&
                factory)
            {
                SIZE size{ 128, 128 };
                HBITMAP hbmp = nullptr;
                if (SUCCEEDED(factory->GetImage(size, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK,
                                                &hbmp)) &&
                    hbmp)
                {
                    Bitmap* bmp = BitmapFromHBitmap(hbmp);
                    DeleteObject(hbmp);
                    r = ResizeIcon(bmp);
                }
                factory->Release();
            }
            item->Release();
        }
    }

    return r;
}

static std::shared_ptr<Bitmap> GetAumidIcon(const std::wstring& aumid)
{
    auto key = L"aumid:" + aumid;
    auto f = g_iconCache.find(key);
    if (f != g_iconCache.end())
        return f->second;

    auto r = LoadAumidIcon(aumid);
    g_iconCache[key] = r;
    return r;
}

static bool ActivateStoreApp(const std::wstring& aumid, const std::wstring& args = {})
{
    IApplicationActivationManager* mgr = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_IApplicationActivationManager, (void**)&mgr)) ||
        !mgr)
        return false;

    DWORD pid = 0;
    HRESULT hr = mgr->ActivateApplication(aumid.c_str(),
                                          args.empty() ? nullptr : args.c_str(),
                                          AO_NONE, &pid);
    mgr->Release();
    return SUCCEEDED(hr);
}

static std::shared_ptr<Bitmap> GetIconFor(const Item& it, bool fallbackFolder = false)
{
    if (fallbackFolder) return g_folderIcon;

    if (!it.iconPath.empty() && FileExists(it.iconPath))
    {
        auto key = L"file:" + it.iconPath;
        auto f = g_iconCache.find(key);
        if (f != g_iconCache.end()) return f->second;

        std::shared_ptr<Bitmap> r;
        std::wstring ext = ExtensionOf(it.iconPath);
        if (ext == L".exe")
        {
            r = LoadShellIcon(it.iconPath);
        }
        else
        {
            Bitmap* b = Bitmap::FromFile(it.iconPath.c_str(), FALSE);
            r = ResizeIcon(b);
        }

        if (r)
        {
            g_iconCache[key] = r;
            return r;
        }
    }

    if (it.type == L"aumid")
        return it.aumid.empty() ? nullptr : GetAumidIcon(it.aumid);

    if (it.type == L"url") return nullptr;
    if (it.IsFolder()) return g_folderIcon;

    std::wstring p = it.path;
    if (p.empty()) p = it.command;
    if (p.empty()) p = it.target;
    if (p.empty()) return nullptr;
    if (it.type == L"command") p = ResolveCommand(p);
    if (p.empty() || (!FileExists(p) && !DirExists(p))) return nullptr;

    auto key = L"shell:" + p;
    auto f = g_iconCache.find(key);
    if (f != g_iconCache.end()) return f->second;
    auto r = LoadShellIcon(p);
    g_iconCache[key] = r;
    return r;
}

static std::shared_ptr<Bitmap> DownscaleIcon(Bitmap* src, int size)
{
    if (!src || size <= 0) return nullptr;

    Rect full(0, 0, (INT)src->GetWidth(), (INT)src->GetHeight());
    BitmapData sd{};
    if (src->LockBits(&full, ImageLockModeRead, PixelFormat32bppPARGB, &sd) != Ok)
        return nullptr;

    auto dst = std::make_shared<Bitmap>(size, size, PixelFormat32bppPARGB);
    Rect dr(0, 0, size, size);
    BitmapData dd{};
    if (dst->LockBits(&dr, ImageLockModeWrite, PixelFormat32bppPARGB, &dd) != Ok)
    {
        src->UnlockBits(&sd);
        return nullptr;
    }

    float fx = (float)full.Width / (float)size;
    float fy = (float)full.Height / (float)size;

    for (int y = 0; y < size; ++y)
    {
        int y0 = (int)(y * fy);
        int y1 = std::max(y0 + 1, (int)((y + 1) * fy));
        if (y1 > full.Height) y1 = full.Height;

        BYTE* outRow = (BYTE*)dd.Scan0 + (size_t)y * dd.Stride;
        for (int x = 0; x < size; ++x)
        {
            int x0 = (int)(x * fx);
            int x1 = std::max(x0 + 1, (int)((x + 1) * fx));
            if (x1 > full.Width) x1 = full.Width;

            unsigned long long sa = 0, sr = 0, sg = 0, sb = 0;
            int n = 0;
            for (int sy = y0; sy < y1; ++sy)
            {
                BYTE* row = (BYTE*)sd.Scan0 + (size_t)sy * sd.Stride;
                for (int sx = x0; sx < x1; ++sx)
                {
                    BYTE* p = row + sx * 4;
                    sb += p[0];
                    sg += p[1];
                    sr += p[2];
                    sa += p[3];
                    ++n;
                }
            }

            BYTE* out = outRow + x * 4;
            if (n > 0)
            {
                out[0] = (BYTE)(sb / n);
                out[1] = (BYTE)(sg / n);
                out[2] = (BYTE)(sr / n);
                out[3] = (BYTE)(sa / n);
            }
            else
            {
                out[0] = out[1] = out[2] = out[3] = 0;
            }
        }
    }

    dst->UnlockBits(&dd);
    src->UnlockBits(&sd);
    return dst;
}

static void PreparePreview(Item& folder, int count = 4)
{
    folder.preview.clear();
    folder.previewSmall.clear();
    for (int i = 0; i < (int)folder.items.size() && i < count; ++i)
    {
        Item& c = folder.items[i];
        if (c.IsFolder() && !g_folderIcon) g_folderIcon = LoadShellIcon(L"C:\\Windows");
        if (!c.icon) c.icon = GetIconFor(c);
        folder.preview.push_back(c.icon);
        folder.previewSmall.push_back(c.icon ? DownscaleIcon(c.icon.get(), 36) : nullptr);
    }
}

static void PrepareDeep(Item& folder)
{
    if (!folder.IsFolder()) return;
    for (auto& c : folder.items)
    {
        if (!c.icon) c.icon = GetIconFor(c);
        if (c.IsFolder()) PreparePreview(c);
    }
    PreparePreview(folder);
}

// ---------------------------------------------------------------------------
// Состояние приложения
// ---------------------------------------------------------------------------
struct Layout
{
    int columns = 4;
    int rows = 1;
    int widthDip = 736;
    int heightDip = 548;
};

struct AppState
{
    Config config;
    HWND hwnd = nullptr;
    HINSTANCE instance = nullptr;
    int width = 736;
    int height = 548;
    float scale = 1.0f;
    HDC memDC = nullptr;
    HBITMAP dib = nullptr;
    void* bits = nullptr;

    int selected = -1;
    int hover = -1;
    int hoverButton = -1;
    bool searchMode = false;
    bool searchFocus = true;
    bool caretOn = true;
    std::wstring query;
    Item* currentFolder = nullptr;
    std::vector<Item*> folderStack;
    std::vector<Item*> visible;
    std::vector<RECT> tileRects;
    std::deque<Item> searchStorage;
    std::vector<Item*> dockItems;
    std::vector<RECT> dockRects;
    RECT dockBlock{};
    int hoverDock = -1;
    int pressIndex = -1;
    POINT pressPos{};
    POINT dragPos{};
    bool dragging = false;
    int dragIndex = -1;
    int dropSlot = -1;
    bool dropIntoFolder = false;
    int dropFolderIndex = -1;
    struct TileShift { float ox = 0, oy = 0, tx = 0, ty = 0; };
    std::vector<TileShift> tileShifts;
    float gridX = 0, gridY = 0, gridW = 126, gridH = 124;
    int gridCols = 5;
    int scrollRow = 0;
    int visibleRows = 0;

    int pressDockIndex = -1;
    bool dockDragging = false;
    int dockDragIndex = -1;
    int dockDropSlot = -1;
    std::vector<TileShift> dockShifts;
    RECT searchRect{}, addRect{}, settingsRect{}, closeRect{}, backRect{}, powerRect{};
    Layout layout;

    int suppressHide = 0;
    bool positioning = false;
    HICON trayIcon = nullptr;
    std::wstring activeHotkey;
    std::wstring status;
    DWORD statusUntil = 0;
    bool running = true;
    UINT taskbarCreated = 0;
};

static AppState app;

static void CollectPinned(std::vector<Item>& items, std::vector<Item*>& out)
{
    for (auto& it : items)
    {
        if (it.pinned) out.push_back(&it);
        if (it.IsFolder()) CollectPinned(it.items, out);
    }
}

static std::vector<Item*> PinnedItems()
{
    std::vector<Item*> out;
    CollectPinned(app.config.items, out);
    std::stable_sort(out.begin(), out.end(),
                     [](Item* a, Item* b) { return a->pinOrder < b->pinOrder; });
    return out;
}

static int NextPinOrder()
{
    int mx = -1;
    for (auto* p : PinnedItems())
        mx = std::max(mx, p->pinOrder);
    return mx + 1;
}

static void PreparePinnedIcons()
{
    if (!g_folderIcon)
        g_folderIcon = LoadShellIcon(L"C:\\Windows");
    for (auto* p : PinnedItems())
    {
        if (p && !p->icon)
            p->icon = GetIconFor(*p);
    }
}

static bool IsInside(Item* folder, Item* target)
{
    if (!folder || !target)
        return false;
    for (auto& c : folder->items)
    {
        if (&c == target) return true;
        if (IsInside(&c, target)) return true;
    }
    return false;
}

static void EnsureUids(std::vector<Item>& items)
{
    for (auto& it : items)
    {
        if (it.uid == 0)
            it.uid = g_nextUid++;
        if (it.IsFolder())
            EnsureUids(it.items);
    }
}

static Item* FindByUid(std::vector<Item>& items, unsigned long long uid)
{
    for (auto& it : items)
    {
        if (it.uid == uid)
            return &it;
        if (it.IsFolder())
        {
            if (Item* found = FindByUid(it.items, uid))
                return found;
        }
    }
    return nullptr;
}

static int DockColumnsForWidth(int widthDip)
{
    int avail = widthDip - 2 * 28 - 2 * 22;
    if (avail < 40) return 1;
    return std::max(1, (avail + 10) / 50);
}

static int DockHeightDip(int widthDip)
{
    int n = (int)PinnedItems().size();
    if (n == 0) return 0;
    int cols = DockColumnsForWidth(widthDip);
    int rows = (n + cols - 1) / cols;
    return 8 + rows * 44 + 6;
}

// ---------------------------------------------------------------------------
// JSON / config helpers
// ---------------------------------------------------------------------------
static std::vector<Item*> ChildrenOf(Item* folder)
{
    std::vector<Item*> out;
    if (folder)
    {
        for (auto& c : folder->items) out.push_back(&c);
    }
    else
    {
        for (auto& c : app.config.items) out.push_back(&c);
    }
    return out;
}

static Item* ParentOf(Item* target)
{
    for (auto& root : app.config.items)
    {
        for (auto& child : root.items)
        {
            if (&child == target) return &root;
        }
    }
    return nullptr;
}

static void CollectMatches(std::vector<Item>& items, const std::wstring& q, std::vector<Item*>& out)
{
    for (auto& it : items)
    {
        if (Contains(it.name, q)) out.push_back(&it);
        if (!it.items.empty()) CollectMatches(it.items, q, out);
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
static int IconSizeDip()
{
    return std::clamp(app.config.iconSize, 32, 96);
}

static int TileWidthDip()
{
    return std::max(std::clamp(app.config.tileWidth, 96, 200), IconSizeDip() + 28);
}

static int TileHeightDip()
{
    return std::max(std::clamp(app.config.tileHeight, 96, 200), IconSizeDip() + 44);
}

static bool HasCustomGrid()
{
    return app.config.gridColumns > 0 || app.config.gridRows > 0;
}

static void CursorWorkArea(RECT& work)
{
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;
}

static int MaxGridColumnsForWork(const RECT& work, int tileWidthDip)
{
    int usable = std::max(1, (int)(work.right - work.left) - 96);
    return std::max(1, usable / std::max(1, tileWidthDip + 2));
}

static int MaxGridRowsForWork(const RECT& work, int widthDip, int tileHeightDip)
{
    int usable = std::max(1, (int)(work.bottom - work.top) - (56 + 66 + 16) -
                                 DockHeightDip(widthDip));
    return std::max(1, usable / std::max(1, tileHeightDip));
}

static int MaxGridColumnsForWork(const RECT& work)
{
    return MaxGridColumnsForWork(work, TileWidthDip());
}

static int MaxGridRowsForWork(const RECT& work, int widthDip)
{
    return MaxGridRowsForWork(work, widthDip, TileHeightDip());
}

static Layout ComputeLayout(int count, bool folderHeader)
{
    if (HasCustomGrid())
    {
        RECT work{};
        CursorWorkArea(work);
        if (count <= 0) count = 1;

        Layout fixed;
        int maxCols = MaxGridColumnsForWork(work);

        if (app.config.gridColumns > 0)
        {
            fixed.columns = std::min(app.config.gridColumns, maxCols);
        }
        else
        {
            fixed.columns = std::max(1, (int)std::ceil(count / (double)std::max(1, app.config.gridRows)));
            fixed.columns = std::min(fixed.columns, maxCols);
        }
        fixed.widthDip = std::max(620, fixed.columns * (TileWidthDip() + 2) + 96);

        int maxRows = MaxGridRowsForWork(work, fixed.widthDip);
        if (app.config.gridRows > 0)
            fixed.rows = std::min(app.config.gridRows, maxRows);
        else
        {
            fixed.rows = std::max(1, (int)std::ceil(count / (double)fixed.columns));
            fixed.rows = std::min(fixed.rows, maxRows);
        }

        fixed.heightDip = 56 + 66 + (folderHeader ? 48 : 0) + fixed.rows * TileHeightDip() + 16;
        fixed.heightDip += DockHeightDip(fixed.widthDip);
        return fixed;
    }

    Layout l;
    if (count <= 0) count = 1;
    if (count <= 4) l.columns = count;
    else if (count <= 8) l.columns = 4;
    else
    {
        l.columns = 0;
        double best = 1e9;
        for (int c = 1; c <= 8; ++c)
        {
            int rows = (int)std::ceil(count / (double)c);
            int w = std::max(620, c * (TileWidthDip() + 2) + 96);
            if (w > 1120) continue;
            int h = 56 + 66 + (folderHeader ? 48 : 0) + rows * TileHeightDip() + 16;
            if (h > 700) continue;
            double aspect = (double)w / h;
            double score = std::abs(aspect - 1.45) + (rows * c - count) * 0.08;
            if (score < best)
            {
                best = score;
                l.columns = c;
                l.rows = rows;
                l.widthDip = w;
                l.heightDip = h;
            }
        }
        if (l.columns == 0)
        {
            l.columns = 8;
            l.rows = (int)std::ceil(count / 8.0);
            l.widthDip = 8 * (TileWidthDip() + 2) + 96;
            l.heightDip = std::min(700, 56 + 66 + (folderHeader ? 48 : 0) +
                                            l.rows * TileHeightDip() + 16);
        }
    }
    if (l.columns <= 0) l.columns = 4;
    l.rows = std::max(1, (int)std::ceil(count / (double)l.columns));
    if (count <= 8)
    {
        l.widthDip = std::max(620, l.columns * (TileWidthDip() + 2) + 96);
        l.heightDip = 56 + 66 + (folderHeader ? 48 : 0) + l.rows * TileHeightDip() + 16;
    }

    l.heightDip += DockHeightDip(l.widthDip);
    return l;
}

static void RecreateSurface()
{
    if (app.memDC)
    {
        DeleteDC(app.memDC);
        app.memDC = nullptr;
    }
    if (app.dib)
    {
        DeleteObject(app.dib);
        app.dib = nullptr;
        app.bits = nullptr;
    }

    HDC screen = GetDC(nullptr);
    app.memDC = CreateCompatibleDC(screen);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = app.width;
    bmi.bmiHeader.biHeight = -app.height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    app.dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &app.bits, nullptr, 0);
    SelectObject(app.memDC, app.dib);
    ReleaseDC(nullptr, screen);
}

static void ClampToWorkArea(int& x, int& y, int width, int height)
{
    POINT pt{ x + width / 2, y + height / 2 };
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;
    if (x + width > mi.rcWork.right) x = mi.rcWork.right - width;
    if (y + height > mi.rcWork.bottom) y = mi.rcWork.bottom - height;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;
}

static void CenterOnCursorMonitor()
{
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    const RECT& work = mi.rcWork;
    int x = work.left + (work.right - work.left - app.width) / 2;
    int y = work.top + (work.bottom - work.top - app.height) / 2;
    int margin = (int)std::lround(24 * app.scale);

    if (app.config.position == L"top")
        y = work.top + margin;
    else if (app.config.position == L"bottom")
        y = work.bottom - app.height - margin;
    else if (app.config.position == L"left")
        x = work.left + margin;
    else if (app.config.position == L"right")
        x = work.right - app.width - margin;
    else if (app.config.position == L"custom")
    {
        int spanX = std::max(0, (int)(work.right - work.left) - app.width);
        int spanY = std::max(0, (int)(work.bottom - work.top) - app.height);
        x = work.left + (int)std::lround(app.config.customX * spanX);
        y = work.top + (int)std::lround(app.config.customY * spanY);
    }

    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    if (x + app.width > work.right) x = work.right - app.width;
    if (y + app.height > work.bottom) y = work.bottom - app.height;

    SetWindowPos(app.hwnd, HWND_TOPMOST, x, y, app.width, app.height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Активация окна, даже если фокус был у рабочего стола или другого процесса.
static void ForceForegroundWindow(HWND hwnd)
{
    if (!hwnd) return;

    HWND foreground = GetForegroundWindow();
    DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    DWORD currentThread = GetCurrentThreadId();
    bool attached = false;

    if (foregroundThread && foregroundThread != currentThread)
        attached = AttachThreadInput(foregroundThread, currentThread, TRUE) != FALSE;

    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);

    if (attached)
        AttachThreadInput(foregroundThread, currentThread, FALSE);
}

static void ApplyLayout(int count, bool folderHeader, bool reposition = true)
{
    app.layout = ComputeLayout(count, folderHeader);
    app.scale = GetDpiForWindow(app.hwnd) / 96.0f;
    int w = (int)std::lround(app.layout.widthDip * app.scale);
    int h = (int)std::lround(app.layout.heightDip * app.scale);
    if (w != app.width || h != app.height || !app.memDC)
    {
        app.width = w;
        app.height = h;
        RecreateSurface();
    }

    if (reposition || !app.hwnd || !IsWindowVisible(app.hwnd))
    {
        CenterOnCursorMonitor();
        return;
    }

    // При навигации по папкам не перецентровываем окно: держим якорь на месте.
    RECT old{};
    GetWindowRect(app.hwnd, &old);
    int x = old.left;
    int y = old.top;

    if (app.config.position == L"bottom")
        y = old.bottom - h;
    else if (app.config.position == L"right")
        x = old.right - w;

    ClampToWorkArea(x, y, w, h);
    SetWindowPos(app.hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void SetVisibleItems()
{
    app.visible = ChildrenOf(app.currentFolder);
    app.selected = -1;
    app.hover = -1;
}

// ---------------------------------------------------------------------------
// Отрисовка
// ---------------------------------------------------------------------------
static Color Accent() { return Color(255, 142, 160, 255); }
static Color TextColor() { return Color(255, 242, 245, 255); }
static Color Muted() { return Color(255, 147, 160, 184); }
static Color Dim() { return Color(255, 94, 107, 130); }

static Color FallbackColor(const std::wstring& name)
{
    static const Color palette[] = {
        Color(224, 108, 124, 255), Color(224, 139, 92, 246), Color(224, 192, 132, 252),
        Color(224, 244, 114, 182), Color(224, 251, 113, 133), Color(224, 251, 146, 60),
        Color(224, 251, 191, 36), Color(224, 52, 211, 153), Color(224, 34, 211, 238),
        Color(224, 96, 165, 250)
    };
    unsigned h = 17;
    for (wchar_t c : name) h = h * 31 + (unsigned)c;
    return palette[h % (sizeof(palette) / sizeof(palette[0]))];
}

static std::wstring InitialOf(const Item& it)
{
    if (it.IsFolder()) return L"▣";
    if (it.type == L"url") return L"↗";
    if (it.type == L"settings") return L"⚙";
    if (it.type == L"command") return L"›_";
    return it.name.empty() ? L"?" : it.name.substr(0, 1);
}

static void DrawTile(Graphics& g, Item& it, int index)
{
    float s = app.scale;
    if (index < 0 || index >= (int)app.tileRects.size()) return;
    if (app.dragging && index == app.dragIndex) return;

    RECT r = app.tileRects[index];
    float shiftX = 0, shiftY = 0;
    if (app.dragging && index < (int)app.tileShifts.size())
    {
        shiftX = app.tileShifts[index].ox;
        shiftY = app.tileShifts[index].oy;
    }
    RectF tile((REAL)r.left + shiftX, (REAL)r.top + shiftY, (REAL)(r.right - r.left),
               (REAL)(r.bottom - r.top));
    bool selected = index == app.selected;
    bool hover = index == app.hover;

    if (hover || selected)
    {
        FillRounded(g, RectF(tile.X + 2 * s, tile.Y + 2 * s, tile.Width - 4 * s, tile.Height - 4 * s), 16 * s,
                    selected ? Color(30, 142, 160, 255) : Color(20, 255, 255, 255));
    }
    if (selected)
        StrokeRounded(g, RectF(tile.X + 2 * s, tile.Y + 2 * s, tile.Width - 4 * s, tile.Height - 4 * s), 16 * s, Accent(), 2 * s);

    float iconSize = IconSizeDip() * s;
    float iconX = tile.X + (tile.Width - iconSize) / 2;
    float iconY = tile.Y + 10 * s;

    // Иконки грузятся по мере показа, чтобы большие наборы не тормозили старт.
    if (it.IsFolder())
    {
        if (it.preview.empty() && !it.items.empty())
            PreparePreview(it);
        if (!it.icon)
        {
            if (!g_folderIcon)
                g_folderIcon = LoadShellIcon(L"C:\\Windows");
            it.icon = g_folderIcon;
        }
    }
    else if (!it.icon)
    {
        it.icon = GetIconFor(it);
    }

    if (!it.preview.empty())
    {
        FillRounded(g, RectF(iconX, iconY, iconSize, iconSize), 15 * s, FallbackColor(it.name));
        FillRounded(g, RectF(iconX, iconY, iconSize, iconSize), 15 * s, Color(180, 11, 14, 20));
        float mini = (iconSize - 16 * s) / 2;
        for (int i = 0; i < (int)it.preview.size() && i < 4; ++i)
        {
            float mx = iconX + 6 * s + (i % 2) * (mini + 4 * s);
            float my = iconY + 6 * s + (i / 2) * (mini + 4 * s);
            FillRounded(g, RectF(mx, my, mini, mini), 7 * s, Color(24, 255, 255, 255));
            const auto& img = (i < (int)it.previewSmall.size() && it.previewSmall[i])
                                  ? it.previewSmall[i]
                                  : it.preview[i];
            if (img)
                g.DrawImage(img.get(), RectF(mx + 3 * s, my + 3 * s, mini - 6 * s, mini - 6 * s),
                            0, 0, (REAL)img->GetWidth(), (REAL)img->GetHeight(), UnitPixel);
        }
    }
    else
    {
        FillRounded(g, RectF(iconX, iconY, iconSize, iconSize), 15 * s, FallbackColor(it.name));
        if (it.icon)
        {
            g.DrawImage(it.icon.get(), RectF(iconX + 4 * s, iconY + 4 * s, iconSize - 8 * s, iconSize - 8 * s),
                        0, 0, (REAL)it.icon->GetWidth(), (REAL)it.icon->GetHeight(), UnitPixel);
        }
        else
        {
            if (it.type == L"settings")
            {
                FontFamily glyphFamily(L"Segoe MDL2 Assets");
                Font glyph(&glyphFamily, 26 * s, FontStyleRegular, UnitPixel);
                DrawGlyph(g, L"\uE713", glyph, RectF(iconX, iconY, iconSize, iconSize),
                          Color(255, 255, 255, 255));
            }
            else
            {
                FontFamily family(L"Segoe UI Variable Text");
                Font font(&family, 22 * s, FontStyleRegular, UnitPixel);
                DrawText(g, InitialOf(it), font, RectF(iconX, iconY, iconSize, iconSize),
                         Color(255, 255, 255, 255), StringAlignmentCenter);
            }
        }
    }

    FontFamily family(L"Segoe UI Variable Text");
    Font label(&family, 12.5f * s, FontStyleRegular, UnitPixel);
    DrawText(g, it.name, label, RectF(tile.X, tile.Y + 10 * s + iconSize + 4 * s, tile.Width, 20 * s),
             TextColor(),
             StringAlignmentCenter);

    if (app.dragging && app.dropIntoFolder && index == app.dropFolderIndex)
    {
        float size = IconSizeDip() * s;
        float ix = tile.X + (tile.Width - size) / 2;
        float iy = tile.Y + 10 * s;
        StrokeRounded(g, RectF(ix - 2 * s, iy - 2 * s, size + 4 * s, size + 4 * s), 16 * s,
                      Accent(), 2 * s);
    }
}

static void DrawDock(Graphics& g)
{
    float s = app.scale;
    RectF panel(28 * s, 28 * s, app.width - 56 * s, app.height - 56 * s);

    app.dockItems = PinnedItems();
    app.dockRects.clear();
    app.dockBlock = RECT{};
    int n = (int)app.dockItems.size();
    if (n == 0)
        return;

    int cols = DockColumnsForWidth(app.layout.widthDip);
    int rows = (n + cols - 1) / cols;
    float blockH = 8 * s + rows * 44 * s + 6 * s;
    float bottom = panel.GetBottom() - 16 * s;
    float top = bottom - blockH;
    app.dockBlock = { (LONG)panel.X, (LONG)top, (LONG)panel.GetRight(), (LONG)bottom };

    // лёгкий разделитель между закреплёнными и остальным содержимым
    {
        float lineY = top + 3 * s;
        float lx = panel.X + 60 * s;
        float lw = panel.Width - 120 * s;
        SolidBrush line(Color(40, 255, 255, 255));
        g.FillRectangle(&line, RectF(lx, lineY, lw, 1.0f));
    }

    FontFamily family(L"Segoe UI Variable Text");
    Font initial(&family, 15 * s, FontStyleBold, UnitPixel);

    for (int i = 0; i < n; ++i)
    {
        int r = i / cols;
        int c = i % cols;
        int inRow = std::min(cols, n - r * cols);
        float rowW = inRow * 40 * s + (inRow - 1) * 10 * s;
        float x = panel.X + (panel.Width - rowW) / 2 + c * 50 * s;
        float y = top + 8 * s + r * 44 * s + 2 * s;

        RECT rc{ (LONG)x, (LONG)y, (LONG)(x + 40 * s), (LONG)(y + 40 * s) };
        app.dockRects.push_back(rc);

        if (app.dockDragging && i == app.dockDragIndex)
            continue;

        float shiftX = 0;
        if (app.dockDragging && i < (int)app.dockShifts.size())
            shiftX = app.dockShifts[i].ox;

        RectF dr((REAL)rc.left + shiftX, (REAL)rc.top, (REAL)(rc.right - rc.left),
                 (REAL)(rc.bottom - rc.top));
        Item* it = app.dockItems[i];
        if (!it->icon)
            it->icon = GetIconFor(*it);
        bool hot = app.hoverDock == i;
        FillRounded(g, dr, 12 * s, FallbackColor(it->name));
        if (hot)
            StrokeRounded(g, dr, 12 * s, Accent(), 1.5f);

        if (it->icon)
            g.DrawImage(it->icon.get(), RectF(dr.X + 5 * s, dr.Y + 5 * s, 30 * s, 30 * s),
                        0, 0, (REAL)it->icon->GetWidth(), (REAL)it->icon->GetHeight(), UnitPixel);
        else
            DrawText(g, InitialOf(*it), initial, dr, TextColor(), StringAlignmentCenter);
    }

    if (app.dockDragging && app.dockDropSlot >= 0 && app.dockDropSlot < n)
    {
        int slot = app.dockDropSlot;
        int r = slot / cols;
        int c = slot % cols;
        int inRow = std::min(cols, n - r * cols);
        float rowW = inRow * 40 * s + (inRow - 1) * 10 * s;
        float px = panel.X + (panel.Width - rowW) / 2 + c * 50 * s;
        float py = top + 8 * s + r * 44 * s + 2 * s;
        FillRounded(g, RectF(px, py, 40 * s, 40 * s), 12 * s, Color(16, 255, 255, 255));
        StrokeRounded(g, RectF(px, py, 40 * s, 40 * s), 12 * s, Color(70, 142, 160, 255), 1.5f);
    }

    if (!app.dockDragging && app.hoverDock >= 0 && app.hoverDock < n)
    {
        RECT rc = app.dockRects[app.hoverDock];
        Item* it = app.dockItems[app.hoverDock];
        Font tipFont(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        float tw = MeasureTextWidth(it->name, tipFont) + 18 * s;
        float th = 20 * s;
        float tx = (REAL)rc.left + ((REAL)(rc.right - rc.left) - tw) / 2;
        float ty = (REAL)rc.top - th - 4 * s;
        float minX = panel.X + 8 * s;
        float maxX = panel.GetRight() - 8 * s - tw;
        if (tx < minX) tx = minX;
        if (tx > maxX) tx = maxX;

        FillRounded(g, RectF(tx, ty, tw, th), 6 * s, Color(235, 15, 19, 28));
        StrokeRounded(g, RectF(tx, ty, tw, th), 6 * s, Color(40, 255, 255, 255), 1.0f);
        DrawText(g, it->name, tipFont, RectF(tx, ty, tw, th), TextColor(), StringAlignmentCenter);
    }
}

static void DrawDragGhost(Graphics& g)
{
    Item* it = nullptr;
    if (app.dockDragging && app.dockDragIndex >= 0 &&
        app.dockDragIndex < (int)app.dockItems.size())
        it = app.dockItems[app.dockDragIndex];
    else if (app.dragging && app.dragIndex >= 0 && app.dragIndex < (int)app.visible.size())
        it = app.visible[app.dragIndex];

    if (!it)
        return;

    float s = app.scale;
    float w = IconSizeDip() * s;
    float x = app.dragPos.x - w / 2;
    float y = app.dragPos.y - w / 2;

    FillRounded(g, RectF(x, y, w, w), 16 * s, Color(222, 18, 22, 32));
    StrokeRounded(g, RectF(x, y, w, w), 16 * s, Color(110, 142, 160, 255), 1.0f);
    if (it->icon)
        g.DrawImage(it->icon.get(), RectF(x + 8 * s, y + 6 * s, w - 16 * s, w - 16 * s),
                    0, 0, (REAL)it->icon->GetWidth(), (REAL)it->icon->GetHeight(), UnitPixel);

    FontFamily family(L"Segoe UI Variable Text");
    Font font(&family, 12 * s, FontStyleRegular, UnitPixel);
    DrawText(g, it->name, font, RectF(x - 50 * s, y + w + 2 * s, w + 100 * s, 18 * s),
             TextColor(), StringAlignmentCenter);
}

static void DrawSearchAndHeader(Graphics& g)
{
    float s = app.scale;
    RectF panel(28 * s, 28 * s, app.width - 56 * s, app.height - 56 * s);

    float button = 34 * s;
    float closeX = panel.GetRight() - 18 * s - button;
    float settingsX = closeX - 40 * s;
    float powerX = settingsX - 40 * s;
    float addX = powerX - 40 * s;
    float clockRight = addX - 10 * s;
    float clockW = 52 * s;
    float clockLeft = clockRight - clockW;

    app.closeRect = { (LONG)closeX, (LONG)(panel.Y + 13 * s), (LONG)(closeX + button), (LONG)(panel.Y + 13 * s + button) };
    app.settingsRect = { (LONG)settingsX, (LONG)(panel.Y + 13 * s), (LONG)(settingsX + button), (LONG)(panel.Y + 13 * s + button) };
    app.powerRect = { (LONG)powerX, (LONG)(panel.Y + 13 * s), (LONG)(powerX + button), (LONG)(panel.Y + 13 * s + button) };
    app.addRect = { (LONG)addX, (LONG)(panel.Y + 13 * s), (LONG)(addX + button), (LONG)(panel.Y + 13 * s + button) };

    float searchW = clockLeft - 12 * s - (panel.X + 22 * s);
    if (searchW < 180 * s) searchW = 180 * s;
    app.searchRect = { (LONG)(panel.X + 22 * s), (LONG)(panel.Y + 13 * s), (LONG)(panel.X + 22 * s + searchW), (LONG)(panel.Y + 13 * s + 40 * s) };

    RectF sr((REAL)app.searchRect.left, (REAL)app.searchRect.top, (REAL)(app.searchRect.right - app.searchRect.left),
             (REAL)(app.searchRect.bottom - app.searchRect.top));
    FillRounded(g, sr, 12 * s, Color(16, 255, 255, 255));
    StrokeRounded(g, sr, 12 * s, Color(31, 255, 255, 255));

    FontFamily family(L"Segoe UI Variable Text");
    FontFamily glyphFamily(L"Segoe MDL2 Assets");
    Font glyph(&glyphFamily, 14 * s, FontStyleRegular, UnitPixel);
    Font searchFont(&family, 15 * s, FontStyleRegular, UnitPixel);
    Font clockFont(&family, 13 * s, FontStyleRegular, UnitPixel);
    Font buttonGlyph(&glyphFamily, 15 * s, FontStyleRegular, UnitPixel);

    DrawGlyph(g, L"\uE721", glyph, RectF(sr.X + 8 * s, sr.Y, 24 * s, sr.Height), Muted());

    std::wstring shown = app.query;
    if (shown.empty())
        DrawText(g, L"Поиск приложений и папок", searchFont, RectF(sr.X + 34 * s, sr.Y, sr.Width - 44 * s, sr.Height), Dim());
    else
        DrawText(g, shown, searchFont, RectF(sr.X + 34 * s, sr.Y, sr.Width - 44 * s, sr.Height), TextColor(), StringAlignmentNear, false);

    if (app.searchFocus && app.caretOn)
    {
        Font measureFont(&family, 15 * s, FontStyleRegular, UnitPixel);
        float cx = sr.X + 34 * s + MeasureTextWidth(shown, measureFont) + 1 * s;
        Pen caret(Accent(), 1.5f * s);
        g.DrawLine(&caret, PointF(cx, sr.Y + 9 * s), PointF(cx, sr.GetBottom() - 9 * s));
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t clock[16];
    swprintf_s(clock, L"%02d:%02d", st.wHour, st.wMinute);
    DrawText(g, clock, clockFont, RectF(clockLeft, sr.Y, clockW, sr.Height), Muted(),
             StringAlignmentFar);

    auto DrawButton = [&](RECT r, const wchar_t* glyphText, bool hot)
    {
        RectF br((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
        if (hot) FillRounded(g, br, 10 * s, Color(26, 255, 255, 255));
        DrawGlyph(g, glyphText, buttonGlyph, br, hot ? TextColor() : Muted());
    };
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(app.hwnd, &p);
    auto inRect = [&](RECT r) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; };
    DrawButton(app.powerRect, L"\uE7E8", inRect(app.powerRect));
    DrawButton(app.addRect, L"\uE710", inRect(app.addRect));
    DrawButton(app.settingsRect, L"\uE713", inRect(app.settingsRect));
    DrawButton(app.closeRect, L"\uE711", inRect(app.closeRect));
}

static void DrawContent(Graphics& g)
{
    float s = app.scale;
    RectF panel(28 * s, 28 * s, app.width - 56 * s, app.height - 56 * s);
    float top = panel.Y + 66 * s;
    if (app.currentFolder && !app.searchMode)
    {
        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");
        FontFamily glyphFamily(L"Segoe MDL2 Assets");
        Font glyph(&glyphFamily, 16 * s, FontStyleRegular, UnitPixel);
        Font title(&displayFamily, 21 * s, FontStyleBold, UnitPixel);

        app.backRect = { (LONG)(panel.X + 22 * s), (LONG)(top + 6 * s), (LONG)(panel.X + 58 * s), (LONG)(top + 42 * s) };
        RectF backRect((REAL)app.backRect.left, (REAL)app.backRect.top, 36 * s, 36 * s);
        bool backHot = app.hoverButton == 3;
        if (backHot)
            FillRounded(g, backRect, 10 * s, Color(26, 255, 255, 255));
        DrawGlyph(g, L"\uE72B", glyph, backRect, backHot ? TextColor() : Muted());

        float nameX = panel.X + 70 * s;
        RectF nameRect(nameX, top + 4 * s, panel.Width - 120 * s, 38 * s);
        DrawText(g, app.currentFolder->name, title, nameRect, TextColor());

        StringFormat measureFmt;
        measureFmt.SetAlignment(StringAlignmentNear);
        measureFmt.SetLineAlignment(StringAlignmentCenter);
        measureFmt.SetFormatFlags(StringFormatFlagsNoWrap);
        RectF nameBounds;
        g.MeasureString(app.currentFolder->name.c_str(), (INT)app.currentFolder->name.size(), &title,
                        RectF(0, 0, 10000, 100), &measureFmt, &nameBounds);

        wchar_t count[64];
        swprintf_s(count, L"%d элементов", (int)app.currentFolder->items.size());
        Font small(&family, 12 * s, FontStyleRegular, UnitPixel);
        DrawText(g, count, small, RectF(nameX + nameBounds.Width + 12 * s, top + 11 * s, 220 * s, 24 * s), Dim());
        top += 48 * s;
    }

    app.tileRects.clear();
    if (app.visible.empty())
    {
        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");
        FontFamily glyphFamily(L"Segoe MDL2 Assets");
        Font icon(&glyphFamily, 36 * s, FontStyleRegular, UnitPixel);
        Font title(&displayFamily, 19 * s, FontStyleBold, UnitPixel);
        Font small(&family, 12.5f * s, FontStyleRegular, UnitPixel);

        int pinnedCount = (int)PinnedItems().size();
        float dockH = 0;
        if (pinnedCount > 0)
        {
            int cols = DockColumnsForWidth(app.layout.widthDip);
            int rows = (pinnedCount + cols - 1) / cols;
            dockH = (8 + rows * 44 + 6) * s;
        }

        float availBottom = panel.GetBottom() - 16 * s - dockH;
        float blockH = 104 * s;
        float blockTop = top + (availBottom - top - blockH) / 2;
        if (blockTop < top + 12 * s)
            blockTop = top + 12 * s;
        if (blockTop + blockH > availBottom - 4 * s)
            blockTop = availBottom - 4 * s - blockH;

        DrawGlyph(g, L"\uE8B7", icon, RectF(0, blockTop, (REAL)app.width, 44 * s), Dim());
        DrawText(g, app.searchMode ? L"Ничего не найдено" : L"Пока пусто", title,
                 RectF(0, blockTop + 52 * s, (REAL)app.width, 26 * s), TextColor(),
                 StringAlignmentCenter);
        DrawText(g, app.searchMode ? L"Попробуйте другой запрос" : L"Добавьте приложение или папку",
                 small, RectF(0, blockTop + 82 * s, (REAL)app.width, 20 * s), Muted(),
                 StringAlignmentCenter);
        DrawDock(g);
        return;
    }

    int columns = app.layout.columns;
    if (app.searchMode && !HasCustomGrid())
    {
        columns = std::max(1, (int)((app.width - 96 * s) / (TileWidthDip() * s)));
    }
    int count = (int)app.visible.size();
    float tileW = TileWidthDip() * s;
    float tileH = TileHeightDip() * s;
    float startX = (app.width - columns * tileW) / 2.0f;
    float startY = top + 4 * s;

    app.gridCols = columns;
    app.gridX = startX;
    app.gridY = startY;
    app.gridW = tileW;
    app.gridH = tileH;

    // Область сетки ограничена доком снизу: при большом наборе нужна прокрутка.
    float dockH = DockHeightDip(app.layout.widthDip) * s;
    float gridTop = startY;
    // Восемь пикселей — верхний отступ дока, сетке они не мешают.
    float gridBottom = panel.GetBottom() - 16 * s - dockH + 8 * s;
    int rows = (count + columns - 1) / columns;
    app.visibleRows = std::max(1, (int)((gridBottom - gridTop) / tileH));
    int maxFirstRow = std::max(0, rows - app.visibleRows);
    if (app.scrollRow > maxFirstRow) app.scrollRow = maxFirstRow;
    if (app.scrollRow < 0) app.scrollRow = 0;
    if (rows <= app.visibleRows) app.scrollRow = 0;

    for (int i = 0; i < count; ++i)
    {
        int col = i % columns;
        int row = i / columns;
        RECT r{};
        if (row < app.scrollRow || row >= app.scrollRow + app.visibleRows)
        {
            app.tileRects.push_back(r);
            continue;
        }
        int shownRow = row - app.scrollRow;
        r.left = (LONG)(startX + col * tileW);
        r.top = (LONG)(startY + shownRow * tileH);
        r.right = (LONG)(r.left + tileW);
        r.bottom = (LONG)(r.top + tileH);
        app.tileRects.push_back(r);
        DrawTile(g, *app.visible[i], i);
    }

    if (rows > app.visibleRows)
    {
        float trackH = gridBottom - gridTop;
        float thumbH = std::max(24 * s, trackH * app.visibleRows / (float)rows);
        float t = maxFirstRow > 0 ? app.scrollRow / (float)maxFirstRow : 0.0f;
        float ty = gridTop + t * (trackH - thumbH);
        FillRounded(g, RectF(panel.GetRight() - 10 * s, ty, 3 * s, thumbH), 1.5f * s,
                    Color(70, 255, 255, 255));
    }

    if (app.dragging && !app.dropIntoFolder && app.dropSlot >= 0 &&
        app.dropSlot < count)
    {
        int col = app.dropSlot % columns;
        int row = app.dropSlot / columns;
        float px = startX + col * tileW;
        float py = startY + row * tileH;
        FillRounded(g, RectF(px + 2 * s, py + 2 * s, tileW - 4 * s, tileH - 4 * s), 16 * s,
                    Color(16, 255, 255, 255));
        StrokeRounded(g, RectF(px + 2 * s, py + 2 * s, tileW - 4 * s, tileH - 4 * s), 16 * s,
                      Color(70, 142, 160, 255), 1.5f);
    }

    DrawDock(g);
}


static ID2D1Factory* g_d2dFactory = nullptr;
static IDWriteFactory* g_dwFactory = nullptr;
static ID2D1DCRenderTarget* g_dcTarget = nullptr;
static ID2D1SolidColorBrush* g_textBrush = nullptr;
static std::unordered_map<std::wstring, IDWriteTextFormat*> g_textFormats;

static bool EnsureTextEngine()
{
    if (!g_d2dFactory)
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory, nullptr,
                          (void**)&g_d2dFactory);
    if (!g_dwFactory)
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kDWriteFactoryIID, (IUnknown**)&g_dwFactory);
    if (!g_d2dFactory || !g_dwFactory)
        return false;

    if (!g_dcTarget)
    {
        D2D1_RENDER_TARGET_PROPERTIES props{};
        props.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
        props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX = 0;
        props.dpiY = 0;
        props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
        props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
        g_d2dFactory->CreateDCRenderTarget(&props, &g_dcTarget);
    }
    return g_dcTarget != nullptr;
}

static IDWriteTextFormat* GetTextFormat(const TextCommand& c)
{
    wchar_t key[320];
    swprintf_s(key, L"%s|%.2f|%d|%d|%d|%d|%d", c.family.c_str(), c.size, c.bold ? 1 : 0,
               c.italic ? 1 : 0, c.align, c.lineAlign, c.trim ? 1 : 0);

    auto found = g_textFormats.find(key);
    if (found != g_textFormats.end())
        return found->second;

    IDWriteTextFormat* fmt = nullptr;
    g_dwFactory->CreateTextFormat(c.family.empty() ? L"Segoe UI" : c.family.c_str(), nullptr,
                                  c.bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                  c.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, c.size, L"ru-ru", &fmt);
    if (!fmt)
        return nullptr;

    fmt->SetTextAlignment(c.align == (int)StringAlignmentCenter   ? DWRITE_TEXT_ALIGNMENT_CENTER
                          : c.align == (int)StringAlignmentFar    ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                                  : DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt->SetParagraphAlignment(c.lineAlign == (int)StringAlignmentCenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                               : c.lineAlign == (int)StringAlignmentFar  ? DWRITE_PARAGRAPH_ALIGNMENT_FAR
                                                                         : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    if (c.trim)
    {
        DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* sign = nullptr;
        g_dwFactory->CreateEllipsisTrimmingSign(fmt, &sign);
        fmt->SetTrimming(&trimming, sign);   // sign остаётся во владении format
    }

    g_textFormats[key] = fmt;
    return fmt;
}

static float MeasureTextWidthDWrite(const std::wstring& text, Font& font)
{
    if (!EnsureTextEngine())
        return -1.0f;

    TextCommand c;
    FillFontInfo(c, font);
    c.align = 0;
    c.lineAlign = 1;
    c.trim = false;

    IDWriteTextFormat* fmt = GetTextFormat(c);
    if (!fmt)
        return -1.0f;

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(g_dwFactory->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt,
                                             8192.0f, 200.0f, &layout)) ||
        !layout)
        return -1.0f;

    float x = 0, y = 0;
    DWRITE_HIT_TEST_METRICS htm{};
    float w = -1.0f;
    if (SUCCEEDED(layout->HitTestTextPosition((UINT32)text.size(), FALSE, &x, &y, &htm)))
        w = x;
    if (w < 0.0f)
    {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m)))
            w = m.widthIncludingTrailingWhitespace;
    }

    layout->Release();
    return w;
}

static void RenderQueuedTextTo(HDC dc, int width, int height)
{
    if (g_textCommands.empty() || !dc)
        return;
    if (!EnsureTextEngine())
        return;

    RECT rc{ 0, 0, width, height };
    if (FAILED(g_dcTarget->BindDC(dc, &rc)))
        return;

    g_dcTarget->BeginDraw();
    g_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    for (const auto& c : g_textCommands)
    {
        IDWriteTextFormat* fmt = GetTextFormat(c);
        if (!fmt)
            continue;
        if (!g_textBrush)
            g_dcTarget->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &g_textBrush);
        if (!g_textBrush)
            break;

        g_textBrush->SetColor(D2D1::ColorF(c.color.GetR() / 255.0f, c.color.GetG() / 255.0f,
                                           c.color.GetB() / 255.0f, c.color.GetA() / 255.0f));
        D2D1_RECT_F r = D2D1::RectF(c.rect.X, c.rect.Y, c.rect.GetRight(), c.rect.GetBottom());
        g_dcTarget->DrawTextW(c.text.c_str(), (UINT32)c.text.size(), fmt, &r, g_textBrush);
    }

    g_dcTarget->EndDraw();
}

static void Render()
{
    if (!app.bits) return;
    g_textCommands.clear();
    Bitmap bmp(app.width, app.height, app.width * 4, PixelFormat32bppPARGB, (BYTE*)app.bits);
    Graphics gfx(&bmp);
    gfx.SetSmoothingMode(SmoothingModeAntiAlias);
    gfx.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    gfx.SetPixelOffsetMode(PixelOffsetModeNone);
    gfx.Clear(Color(0, 0, 0, 0));

    float s = app.scale;

    for (int i = 0; i < 6; ++i)
    {
        float inset = 24 * s - i * 3 * s;
        RectF shadow(inset, inset, app.width - inset * 2, app.height - inset * 2);
        FillRounded(gfx, shadow, 22 * s, Color(12 + i * 6, 0, 0, 0));
    }

    RectF panel(28 * s, 28 * s, app.width - 56 * s, app.height - 56 * s);
    GraphicsPath path;
    AddRoundedRect(path, panel, 22 * s);
    LinearGradientBrush bg(panel, Color(217, 11, 14, 20), Color(230, 22, 27, 40), 45.0f);
    gfx.FillPath(&bg, &path);
    Pen border(Color(31, 255, 255, 255), 1.0f);
    gfx.DrawPath(&border, &path);
    Pen top(Color(40, 255, 255, 255), 1.0f);
    gfx.DrawLine(&top, PointF(panel.X + 30 * s, panel.Y + 1), PointF(panel.GetRight() - 30 * s, panel.Y + 1));

    if (!app.positioning)
        DrawSearchAndHeader(gfx);
    DrawContent(gfx);

    if (app.positioning)
    {
        RectF bar(panel.X + 22 * s, panel.Y + 13 * s, panel.Width - 44 * s, 40 * s);
        FillRounded(gfx, bar, 12 * s, Color(235, 18, 22, 32));
        StrokeRounded(gfx, bar, 12 * s, Accent(), 1.0f);
        FontFamily family(L"Segoe UI Variable Text");
        Font font(&family, 13 * s, FontStyleRegular, UnitPixel);
        DrawText(gfx, L"Перетащите окно мышью  •  Enter — сохранить  •  Esc — отмена",
                 font, bar, TextColor(), StringAlignmentCenter);
    }

    DrawDragGhost(gfx);
    RenderQueuedTextTo(app.memDC, app.width, app.height);

    HDC screen = GetDC(nullptr);
    POINT pt{ 0, 0 };
    RECT wr{};
    GetWindowRect(app.hwnd, &wr);
    pt.x = wr.left;
    pt.y = wr.top;
    SIZE size{ app.width, app.height };
    POINT src{ 0, 0 };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(app.hwnd, screen, &pt, &size, app.memDC, &src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

static void AnimateTileShifts()
{
    bool moving = false;
    for (auto& sh : app.tileShifts)
    {
        sh.ox += (sh.tx - sh.ox) * 0.35f;
        sh.oy += (sh.ty - sh.oy) * 0.35f;
        if (std::fabs(sh.tx - sh.ox) > 0.4f || std::fabs(sh.ty - sh.oy) > 0.4f)
            moving = true;
        else
        {
            sh.ox = sh.tx;
            sh.oy = sh.ty;
        }
    }

    for (auto& sh : app.dockShifts)
    {
        sh.ox += (sh.tx - sh.ox) * 0.35f;
        if (std::fabs(sh.tx - sh.ox) > 0.4f)
            moving = true;
        else
            sh.ox = sh.tx;
    }

    if (!moving && app.hwnd)
        KillTimer(app.hwnd, TIMER_DRAG);

    Render();
}

// ---------------------------------------------------------------------------
// Действия
// ---------------------------------------------------------------------------
static void SetStatus(const std::wstring& text, bool error = false)
{
    (void)text;
    (void)error;
}

static void ClearSelection()
{
    app.selected = -1;
    app.hover = -1;
}

static void RefreshState()
{
    if (app.currentFolder) PrepareDeep(*app.currentFolder);
    PreparePinnedIcons();
    SetVisibleItems();
    ApplyLayout((int)app.visible.size(), app.currentFolder != nullptr && !app.searchMode, false);
    Render();
}

static void ShowRoot()
{
    app.searchMode = false;
    app.currentFolder = nullptr;
    app.folderStack.clear();
    app.query.clear();
    app.scrollRow = 0;
    ClearSelection();
    SetVisibleItems();
    ApplyLayout((int)app.visible.size(), false, false);
    Render();
}

static void ShowFolder(Item* folder)
{
    app.searchMode = false;
    app.query.clear();
    app.scrollRow = 0;
    ClearSelection();
    app.currentFolder = folder;
    PrepareDeep(*folder);
    SetVisibleItems();
    ApplyLayout((int)app.visible.size(), true, false);
    Render();
}

static void OpenFolder(Item* folder)
{
    if (!folder || !folder->IsFolder()) return;
    if (app.currentFolder && app.currentFolder != folder) app.folderStack.push_back(app.currentFolder);
    ShowFolder(folder);
}

static void BackOneLevel()
{
    app.searchMode = false;
    app.query.clear();
    ClearSelection();
    if (!app.folderStack.empty())
    {
        app.currentFolder = app.folderStack.back();
        app.folderStack.pop_back();
        PrepareDeep(*app.currentFolder);
        SetVisibleItems();
        ApplyLayout((int)app.visible.size(), true, false);
    }
    else
    {
        ShowRoot();
    }
    Render();
}

static std::wstring KnownFolderPath(REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) && raw)
        out = raw;
    if (raw)
        CoTaskMemFree(raw);
    return out;
}

static bool ResolveShortcut(const std::wstring& path, std::wstring& target, std::wstring& args)
{
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IShellLinkW, (void**)&link)) ||
        !link)
        return false;

    bool ok = false;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&file)) && file)
    {
        if (SUCCEEDED(file->Load(path.c_str(), STGM_READ)))
        {
            wchar_t buffer[MAX_PATH]{};
            WIN32_FIND_DATAW data{};
            if (SUCCEEDED(link->GetPath(buffer, MAX_PATH, &data, SLGP_RAWPATH)) && buffer[0])
            {
                wchar_t argsBuffer[1024]{};
                link->GetArguments(argsBuffer, 1024);
                target = buffer;
                args = argsBuffer;
                ok = true;
            }
        }
        file->Release();
    }
    link->Release();
    return ok;
}

static bool ResolveAumidExecutable(const std::wstring& aumid, std::wstring& exe)
{
    exe.clear();
    if (aumid.empty()) return false;

    if (aumid.size() > 2 && aumid[1] == L':' && (aumid[2] == L'\\' || aumid[2] == L'/'))
    {
        if (FileExists(aumid) || DirExists(aumid))
        {
            exe = aumid;
            return true;
        }
        return false;
    }

    if (aumid[0] == L'{')
    {
        size_t close = aumid.find(L'}');
        if (close != std::wstring::npos)
        {
            CLSID id{};
            std::wstring idText = aumid.substr(0, close + 1);
            if (SUCCEEDED(CLSIDFromString(idText.c_str(), &id)))
            {
                const KNOWNFOLDERID* folders[] = {
                    &FOLDERID_System, &FOLDERID_SystemX86,
                    &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86,
                    &FOLDERID_Windows
                };
                for (const KNOWNFOLDERID* folder : folders)
                {
                    if (!IsEqualGUID(id, *folder)) continue;

                    std::wstring rest = aumid.substr(close + 1);
                    while (!rest.empty() && (rest.front() == L'\\' || rest.front() == L'/'))
                        rest.erase(rest.begin());

                    std::wstring base = KnownFolderPath(*folder);
                    if (base.empty()) continue;

                    std::wstring path = Join(base, rest);
                    if (FileExists(path))
                    {
                        exe = path;
                        return true;
                    }
                }
            }
        }
    }

    // Windows Terminal: exe-алиас запускается с повышением.
    if (Lower(aumid).rfind(L"microsoft.windowsterminal", 0) == 0)
    {
        std::wstring alias = Join(Join(KnownFolderPath(FOLDERID_LocalAppData),
                                       L"Microsoft\\WindowsApps"), L"wt.exe");
        if (FileExists(alias))
        {
            exe = alias;
            return true;
        }
    }
    return false;
}

static bool Launch(Item& it, bool elevated)
{
    if (it.IsFolder())
    {
        OpenFolder(&it);
        return true;
    }

    HINSTANCE r = nullptr;
    const wchar_t* verb = elevated && it.CanElevate() ? L"runas" : L"open";

    if (it.type == L"settings")
    {
        r = ShellExecuteW(app.hwnd, L"open", it.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    else if (it.type == L"url")
    {
        r = ShellExecuteW(app.hwnd, L"open", it.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    else if (it.type == L"command")
    {
        std::wstring cmd = it.command;
        r = ShellExecuteW(app.hwnd, verb, cmd.c_str(), it.args.c_str(),
                          it.workDir.empty() ? nullptr : it.workDir.c_str(), SW_SHOWNORMAL);
    }
    else if (it.type == L"aumid")
    {
        if (elevated)
        {
            std::wstring exe;
            if (!ResolveAumidExecutable(it.aumid, exe))
            {
                SetStatus(L"Это приложение нельзя запустить от администратора.", true);
                return false;
            }

            std::wstring args = it.args;
            r = ShellExecuteW(app.hwnd, L"runas", exe.c_str(),
                              args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNORMAL);
        }
        else if (ActivateStoreApp(it.aumid, it.args))
        {
            ShowWindow(app.hwnd, SW_HIDE);
            ClearSelection();
            return true;
        }
        else
        {
            std::wstring args = L"shell:AppsFolder\\" + it.aumid;
            r = ShellExecuteW(app.hwnd, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        }
    }
    else
    {
        std::wstring wd = it.path.empty() ? L"" : DirOf(it.path);
        if (elevated && ExtensionOf(it.path) == L".lnk")
        {
            // Для ярлыка поднимаем его цель, иначе UAC может не сработать.
            std::wstring target, args;
            if (ResolveShortcut(it.path, target, args))
            {
                std::wstring targetDir = DirOf(target);
                r = ShellExecuteW(app.hwnd, L"runas", target.c_str(),
                                  args.empty() ? nullptr : args.c_str(),
                                  targetDir.empty() ? nullptr : targetDir.c_str(),
                                  SW_SHOWNORMAL);
            }
            else
            {
                r = ShellExecuteW(app.hwnd, verb, it.path.c_str(), nullptr,
                                  wd.empty() ? nullptr : wd.c_str(), SW_SHOWNORMAL);
            }
        }
        else
        {
            r = ShellExecuteW(app.hwnd, verb, it.path.c_str(), nullptr,
                              wd.empty() ? nullptr : wd.c_str(), SW_SHOWNORMAL);
        }
    }

    if ((INT_PTR)r <= 32)
    {
        int err = (int)(INT_PTR)r;
        if (err == 5 || err == 31 || err == 1223)
            SetStatus(L"Запуск от имени администратора отменён.", true);
        else
            SetStatus(L"Не удалось запустить: " + it.name, true);
        return false;
    }

    ShowWindow(app.hwnd, SW_HIDE);
    ClearSelection();
    return true;
}

static void ActivateSelected(bool elevated)
{
    if (app.selected >= 0 && app.selected < (int)app.visible.size())
        Launch(*app.visible[app.selected], elevated);
}

struct SettingsPage
{
    const wchar_t* name;
    const wchar_t* uri;
};

static const SettingsPage kSettingsPages[] = {
    { L"Дисплей", L"ms-settings:display" },
    { L"Звук", L"ms-settings:sound" },
    { L"Сеть и Интернет", L"ms-settings:network" },
    { L"Wi-Fi", L"ms-settings:network-wifi" },
    { L"VPN", L"ms-settings:network-vpn" },
    { L"Прокси", L"ms-settings:network-proxy" },
    { L"Мобильный хот-спот", L"ms-settings:network-mobilehotspot" },
    { L"Bluetooth и устройства", L"ms-settings:bluetooth" },
    { L"Принтеры и сканеры", L"ms-settings:printers" },
    { L"Приложения", L"ms-settings:appsfeatures" },
    { L"Установленные приложения", L"ms-settings:installed-apps" },
    { L"Приложения по умолчанию", L"ms-settings:defaultapps" },
    { L"Автозапуск", L"ms-settings:startupapps" },
    { L"Обновление Windows", L"ms-settings:windowsupdate" },
    { L"Безопасность Windows", L"ms-settings:windowsdefender" },
    { L"Персонализация", L"ms-settings:personalization" },
    { L"Фон", L"ms-settings:personalization-background" },
    { L"Цвета", L"ms-settings:colors" },
    { L"Темы", L"ms-settings:themes" },
    { L"Экран блокировки", L"ms-settings:lockscreen" },
    { L"Панель задач", L"ms-settings:taskbar" },
    { L"Шрифты", L"ms-settings:fonts" },
    { L"Дата и время", L"ms-settings:dateandtime" },
    { L"Язык и регион", L"ms-settings:regionlanguage" },
    { L"Игры", L"ms-settings:gaming-gamebar" },
    { L"Специальные возможности", L"ms-settings:easeofaccess" },
    { L"Конфиденциальность", L"ms-settings:privacy" },
    { L"Камера", L"ms-settings:privacy-webcam" },
    { L"Микрофон", L"ms-settings:privacy-microphone" },
    { L"Расположение", L"ms-settings:privacy-location" },
    { L"Учётные записи", L"ms-settings:yourinfo" },
    { L"Параметры входа", L"ms-settings:signinoptions" },
    { L"Семья", L"ms-settings:family-group" },
    { L"Мышь", L"ms-settings:mousetouchpad" },
    { L"Клавиатура", L"ms-settings:keyboard" },
    { L"Перо и Windows Ink", L"ms-settings:pen" },
    { L"Электропитание", L"ms-settings:powersleep" },
    { L"Аккумулятор", L"ms-settings:batterysaver" },
    { L"Память", L"ms-settings:storagesense" },
    { L"Резервное копирование", L"ms-settings:backup" },
    { L"Восстановление", L"ms-settings:recovery" },
    { L"Активация", L"ms-settings:activation" },
    { L"Устранение неполадок", L"ms-settings:troubleshoot" },
    { L"О системе", L"ms-settings:about" },
    { L"Для разработчиков", L"ms-settings:developers" },
};

static const GUID kDBGUID_SQL = {
    0xc8b521fb, 0x5cf3, 0x11ce, { 0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d }
};

static bool SearchIndexFiles(const std::wstring& query, std::vector<Item>& out, int limit)
{
    out.clear();

    IDataInitialize* init = nullptr;
    if (FAILED(CoCreateInstance(CLSID_MSDAINITIALIZE, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IDataInitialize, (void**)&init)) ||
        !init)
        return false;

    IDBInitialize* db = nullptr;
    HRESULT hr = init->GetDataSource(nullptr, CLSCTX_INPROC_SERVER,
                                     L"Provider=Search.CollatorDSO;Extended Properties='Application=Windows';",
                                     IID_IDBInitialize, (IUnknown**)&db);
    init->Release();
    if (FAILED(hr) || !db)
        return false;

    if (FAILED(db->Initialize()))
    {
        db->Release();
        return false;
    }

    IDBCreateSession* createSession = nullptr;
    IDBCreateCommand* createCommand = nullptr;
    ICommandText* command = nullptr;
    IRowset* rowset = nullptr;
    IAccessor* accessor = nullptr;
    HACCESSOR handle = DB_NULL_HACCESSOR;

    do
    {
        if (FAILED(db->QueryInterface(IID_IDBCreateSession, (void**)&createSession)) || !createSession)
            break;
        if (FAILED(createSession->CreateSession(nullptr, IID_IDBCreateCommand, (IUnknown**)&createCommand)) ||
            !createCommand)
            break;
        if (FAILED(createCommand->CreateCommand(nullptr, IID_ICommandText, (IUnknown**)&command)) || !command)
            break;

        std::wstring term;
        for (wchar_t c : query)
        {
            term += c;
            if (c == L'\'')
                term += L'\'';
        }

        std::wstring sql = L"SELECT TOP " + std::to_wstring(limit) +
                           L" System.ItemPathDisplay, System.ItemNameDisplay"
                           L" FROM SYSTEMINDEX WHERE CONTAINS('\"";
        sql += term;
        sql += L"*\"')";

        if (FAILED(command->SetCommandText(kDBGUID_SQL, sql.c_str())))
            break;
        if (FAILED(command->Execute(nullptr, IID_IRowset, nullptr, nullptr, (IUnknown**)&rowset)) || !rowset)
            break;
        if (FAILED(rowset->QueryInterface(IID_IAccessor, (void**)&accessor)) || !accessor)
            break;

        struct Row
        {
            DBLENGTH pathLen;
            DWORD pathStatus;
            wchar_t path[1024];
            DBLENGTH nameLen;
            DWORD nameStatus;
            wchar_t name[260];
        };

        DBBINDING binds[2]{};
        binds[0].iOrdinal = 1;
        binds[0].obValue = offsetof(Row, path);
        binds[0].obLength = offsetof(Row, pathLen);
        binds[0].obStatus = offsetof(Row, pathStatus);
        binds[0].cbMaxLen = sizeof(((Row*)0)->path);
        binds[0].wType = DBTYPE_WSTR;
        binds[0].dwMemOwner = DBMEMOWNER_CLIENTOWNED;
        binds[0].eParamIO = DBPARAMIO_NOTPARAM;

        binds[1].iOrdinal = 2;
        binds[1].obValue = offsetof(Row, name);
        binds[1].obLength = offsetof(Row, nameLen);
        binds[1].obStatus = offsetof(Row, nameStatus);
        binds[1].cbMaxLen = sizeof(((Row*)0)->name);
        binds[1].wType = DBTYPE_WSTR;
        binds[1].dwMemOwner = DBMEMOWNER_CLIENTOWNED;
        binds[1].eParamIO = DBPARAMIO_NOTPARAM;

        DBBINDSTATUS bindStatus[2]{};
        if (FAILED(accessor->CreateAccessor(DBACCESSOR_ROWDATA, 2, binds, sizeof(Row), &handle, bindStatus)))
            break;

        while (true)
        {
            HROW* rows = nullptr;
            DBCOUNTITEM obtained = 0;
            HRESULT next = rowset->GetNextRows(DB_NULL_HCHAPTER, 0, 1, &obtained, &rows);
            if (next == DB_S_ENDOFROWSET || FAILED(next) || !rows || obtained == 0)
                break;

            Row data{};
            if (SUCCEEDED(rowset->GetData(rows[0], handle, &data)))
            {
                std::wstring path = data.path;
                if (!path.empty())
                {
                    Item it;
                    it.type = L"app";
                    it.path = path;
                    it.name = data.name[0] ? data.name : FileNameOf(path);
                    out.push_back(std::move(it));
                }
            }
            rowset->ReleaseRows(1, rows, nullptr, nullptr, nullptr);
        }
    } while (false);

    if (accessor && handle != DB_NULL_HACCESSOR)
        accessor->ReleaseAccessor(handle, nullptr);
    if (accessor) accessor->Release();
    if (rowset) rowset->Release();
    if (command) command->Release();
    if (createCommand) createCommand->Release();
    if (createSession) createSession->Release();
    db->Release();

    return !out.empty();
}

static void UpdateSearch()
{
    app.scrollRow = 0;

    if (app.query.empty())
    {
        app.searchMode = false;
        SetVisibleItems();
        ApplyLayout((int)app.visible.size(), app.currentFolder != nullptr, false);
        Render();
        return;
    }

    std::vector<Item*> results;
    bool wasSearching = app.searchMode;
    CollectMatches(app.config.items, app.query, results);

    app.searchStorage.clear();

    std::vector<std::wstring> seenNames;
    std::vector<std::wstring> seenRefs;
    seenNames.reserve(80);
    seenRefs.reserve(80);

    for (auto* item : results)
    {
        seenNames.push_back(Lower(item->name));
        std::wstring ref = item->aumid.empty() ? item->path : item->aumid;
        if (!ref.empty())
            seenRefs.push_back(Lower(ref));
    }

    auto addResult = [&](Item&& item)
    {
        std::wstring name = Lower(item.name);
        for (const auto& seen : seenNames)
        {
            if (seen == name)
                return;
        }

        std::wstring ref = item.aumid.empty() ? item.path : item.aumid;
        if (!ref.empty())
        {
            ref = Lower(ref);
            for (const auto& seen : seenRefs)
            {
                if (seen == ref)
                    return;
            }
            seenRefs.push_back(ref);
        }

        seenNames.push_back(std::move(name));
        app.searchStorage.push_back(std::move(item));
        results.push_back(&app.searchStorage.back());
    };

    std::wstring query = Lower(app.query);

    for (const auto& entry : LoadStoreApps())
    {
        if (results.size() >= 45) break;
        if (Lower(entry.name).find(query) == std::wstring::npos) continue;

        Item it;
        it.type = L"aumid";
        it.name = entry.name;
        it.aumid = entry.aumid;
        addResult(std::move(it));
    }

    for (const auto& page : kSettingsPages)
    {
        if (results.size() >= 55) break;
        if (Lower(page.name).find(query) == std::wstring::npos) continue;

        Item it;
        it.type = L"settings";
        it.name = page.name;
        it.target = page.uri;
        addResult(std::move(it));
    }

    if (app.query.size() >= 2)
    {
        std::vector<Item> files;
        if (SearchIndexFiles(app.query, files, 12))
        {
            for (auto& file : files)
            {
                if (results.size() >= 65) break;
                addResult(std::move(file));
            }
        }
    }

    app.searchMode = true;
    app.visible = results;
    app.selected = results.empty() ? -1 : 0;
    app.hover = -1;

    // Окно поиска — фиксированный размер, чтобы не прыгало при каждом символе.
    if (!wasSearching)
        ApplyLayout(24, false, false);

    Render();
}

static void MoveSelection(int dx, int dy)
{
    if (app.visible.empty()) return;
    if (app.selected < 0)
    {
        app.selected = 0;
        Render();
        return;
    }
    int columns = app.layout.columns;
    if (app.searchMode && !HasCustomGrid())
        columns = std::max(1, (int)((app.width - 96 * app.scale) / (TileWidthDip() * app.scale)));
    int next = app.selected + dx + dy * columns;
    if (next < 0) next = 0;
    if (next >= (int)app.visible.size()) next = (int)app.visible.size() - 1;
    app.selected = next;

    if (app.visibleRows > 0)
    {
        int row = next / columns;
        if (row < app.scrollRow)
            app.scrollRow = row;
        if (row >= app.scrollRow + app.visibleRows)
            app.scrollRow = row - app.visibleRows + 1;
    }
    Render();
}

// ---------------------------------------------------------------------------
// Добавление / удаление / сортировка
// ---------------------------------------------------------------------------
static Item MakeItemFromPath(const std::wstring& path)
{
    Item it;
    it.name = StemOf(path);
    if (DirExists(path))
    {
        it.type = L"app";
        it.name = FileNameOf(path);
        if (it.name.empty()) it.name = path;
        it.path = path;
        return it;
    }

    std::wstring ext = ExtensionOf(path);
    std::wstring dir = DirOf(path);
    if (ext == L".ps1")
    {
        it.type = L"command";
        it.command = L"powershell.exe";
        it.args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + path + L"\"";
        it.workDir = dir;
    }
    else if (ext == L".bat" || ext == L".cmd")
    {
        it.type = L"command";
        it.command = L"cmd.exe";
        it.args = L"/c \"" + path + L"\"";
        it.workDir = dir;
    }
    else if (ext == L".py")
    {
        it.type = L"command";
        it.command = L"python.exe";
        it.args = L"\"" + path + L"\"";
        it.workDir = dir;
    }
    else
    {
        it.type = L"app";
        it.path = path;
    }
    return it;
}

static void AddPaths(const std::vector<std::wstring>& paths)
{
    auto* target = app.currentFolder ? &app.currentFolder->items : &app.config.items;
    int added = 0;
    for (const auto& p : paths)
    {
        if (!FileExists(p) && !DirExists(p)) continue;
        target->push_back(MakeItemFromPath(p));
        added++;
    }
    if (added == 0) return;
    SaveConfig(app.config);
    RefreshState();
    SetStatus(L"Добавлено: " + std::to_wstring(added));
}

// ---------------------------------------------------------------------------
// Импорт из меню «Пуск»
// ---------------------------------------------------------------------------
static std::vector<unsigned char> ReadFileBytes(const std::wstring& path)
{
    std::vector<unsigned char> data;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return data;

    if (fseek(f, 0, SEEK_END) == 0)
    {
        long size = ftell(f);
        if (size > 0)
        {
            data.resize((size_t)size);
            fseek(f, 0, SEEK_SET);
            if (fread(data.data(), 1, data.size(), f) != data.size())
                data.clear();
        }
    }
    fclose(f);
    return data;
}

// Ключ/IV в start2.bin — ASCII-строки из MT19937.
static std::vector<unsigned char> AlphaNumericKey(uint32_t seed, size_t length)
{
    std::mt19937 mt(seed);
    uint32_t v = 0;
    do
    {
        v = mt();
    } while ((v / 0x3E9u) > 0x417873u);
    mt.discard(v % 0x3E9u);

    std::vector<unsigned char> out(length);
    for (size_t i = 0; i < length; ++i)
    {
        uint32_t w = 0;
        do
        {
            w = mt();
        } while ((w / 0x60u) > 0x2AAAAA9u);
        out[i] = (unsigned char)((w % 0x60u) + 0x20u);
    }
    return out;
}

static uint32_t UniformUint(std::mt19937& mt, uint32_t range)
{
    if (range == 0) return 0;
    if (range == 0xFFFFFFFFu) return mt();

    uint64_t bound = (uint64_t)range + 1;
    uint64_t reject = 0x100000000ULL % bound;
    uint32_t v = 0;
    do
    {
        v = mt();
    } while ((uint64_t)v < reject);
    return (uint32_t)(v % bound);
}

static bool Aes256CbcDecrypt(const unsigned char* key, const unsigned char* iv,
                             const std::vector<unsigned char>& cipher,
                             std::vector<unsigned char>& plain)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE keyHandle = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0)
        return false;

    do
    {
        if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                              sizeof(BCRYPT_CHAIN_MODE_CBC), 0) < 0)
            break;

        DWORD objectLength = 0, cb = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objectLength,
                              sizeof(objectLength), &cb, 0) < 0)
            break;

        std::vector<unsigned char> object(objectLength);
        if (BCryptGenerateSymmetricKey(alg, &keyHandle, object.data(), objectLength,
                                       (PUCHAR)key, 32, 0) < 0)
            break;

        plain.resize(cipher.size() + 16);
        ULONG written = 0;
        if (BCryptDecrypt(keyHandle, (PUCHAR)cipher.data(), (ULONG)cipher.size(),
                          nullptr, (PUCHAR)iv, 16,
                          plain.data(), (ULONG)plain.size(), &written, 0) < 0)
            break;

        plain.resize(written);
        if (!plain.empty())
        {
            unsigned char pad = plain.back();
            if (pad >= 1 && pad <= 16 && pad <= plain.size())
                plain.resize(plain.size() - pad);
        }
        ok = !plain.empty();
    } while (false);

    if (keyHandle) BCryptDestroyKey(keyHandle);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static bool ReadStartMenuPins(std::string& out)
{
    std::wstring dir = Join(KnownFolderPath(FOLDERID_LocalAppData), L"Packages");
    dir = Join(dir, L"Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy");
    dir = Join(dir, L"LocalState");

    std::vector<unsigned char> data = ReadFileBytes(Join(dir, L"start2.bin"));

    static const unsigned char magic[16] = {
        0xE2, 0x7A, 0xE1, 0x4B, 0x01, 0xFC, 0x4D, 0x1B,
        0x9C, 0x00, 0x81, 0x0B, 0xDE, 0x6E, 0x51, 0x85
    };
    if (data.size() < 0x2C || memcmp(data.data(), magic, sizeof(magic)) != 0)
        return false;

    uint32_t ftLow = 0, ftHigh = 0, total = 0;
    memcpy(&ftLow, data.data() + 0x20, 4);
    memcpy(&ftHigh, data.data() + 0x24, 4);
    memcpy(&total, data.data() + 0x28, 4);

    if (total <= 0x200) return false;
    size_t cipherLen = (size_t)total - 0x200;
    if (cipherLen % 16 != 0) return false;

    std::mt19937 padMt(0x00AF4D97u ^ ftLow);
    size_t prePad = padMt() & 0x1FF;
    size_t cipherOff = 0x2C + prePad;
    if (cipherOff + cipherLen > data.size()) return false;

    std::vector<unsigned char> cipher(data.begin() + cipherOff,
                                      data.begin() + cipherOff + cipherLen);

    std::mt19937 symMt(ftHigh ^ ftLow ^ 0x3B21D91Eu);
    uint32_t keySeed = symMt();
    UniformUint(symMt, 0x80 - 0x40);
    std::vector<unsigned char> key = AlphaNumericKey(keySeed, 32);

    uint32_t ivSeed = symMt();
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        std::vector<unsigned char> iv = AlphaNumericKey(ivSeed, 16);
        std::vector<unsigned char> plain;
        if (Aes256CbcDecrypt(key.data(), iv.data(), cipher, plain) &&
            !plain.empty() && plain[0] == '{')
        {
            out.assign(plain.begin(), plain.end());
            return true;
        }
        ivSeed = symMt();
    }
    return false;
}

struct PinnedStartApps
{
    std::vector<Item> items;
    int unknown = 0;
    bool failed = false;
};

static bool ResolvePinnedId(const std::wstring& rawId, Item& out)
{
    std::wstring id = rawId;
    if (id.size() > 2 && id[1] == L'~' && (id[0] == L'P' || id[0] == L'W'))
        id = id.substr(2);

    size_t first = id.find_first_not_of(L" \t\r\n");
    size_t last = id.find_last_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return false;
    id = id.substr(first, last - first + 1);

    // Локальный путь: ярлык, exe или папка.
    if (id.size() > 2 && id[1] == L':' && (id[2] == L'\\' || id[2] == L'/'))
    {
        if (!FileExists(id) && !DirExists(id)) return false;
        out = MakeItemFromPath(id);
        return true;
    }

    for (const auto& entry : LoadStoreApps())
    {
        if (Lower(entry.aumid) == Lower(id))
        {
            out.type = L"aumid";
            out.name = entry.name;
            out.aumid = entry.aumid;
            return true;
        }
    }
    return false;
}

// Один и тот же элемент: совпал AUMID, путь или название (в пределах одного типа).
static bool SameItemRef(const Item& a, const Item& b)
{
    if (a.IsFolder() != b.IsFolder())
        return false;
    if (!a.aumid.empty() && !b.aumid.empty() && Lower(a.aumid) == Lower(b.aumid))
        return true;
    if (!a.path.empty() && !b.path.empty() && Lower(a.path) == Lower(b.path))
        return true;
    return !a.name.empty() && Lower(a.name) == Lower(b.name);
}

static bool ContainsItemRef(const std::vector<Item>& items, const Item& ref)
{
    for (const auto& it : items)
    {
        if (SameItemRef(it, ref))
            return true;
        if (it.IsFolder() && ContainsItemRef(it.items, ref))
            return true;
    }
    return false;
}

// Start11 держит закреплённые в HKCU\Software\Stardock\Start8\Start8.ini.
// Папка — запись с parent = -2, её содержимое — записи с parent = индексу папки.
struct Start11Entry
{
    std::wstring id;
    int parent = -1;
    int col = 0;
    int row = 0;
    long order = 0;
    int index = -1;
};

static bool ReadStart11Pinned(std::vector<Item>& items, int& unknown)
{
    DWORD win11 = 1, win11Size = sizeof(win11);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Stardock\\Start8\\Start8.ini\\Start8",
                     L"SubWin11Mode", RRF_RT_REG_DWORD, nullptr, &win11, &win11Size) != ERROR_SUCCESS)
        win11 = 1;

    std::wstring keyPath = L"Software\\Stardock\\Start8\\Start8.ini\\";
    keyPath += win11 ? L"GroupContents11\\$PINNEDDEF$" : L"GroupContents\\$PINNEDDEF$";

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;

    DWORD values = 0, maxName = 0, maxData = 0;
    LONG status = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                   &values, &maxName, &maxData, nullptr, nullptr);
    if (status != ERROR_SUCCESS || values == 0)
    {
        RegCloseKey(key);
        return false;
    }

    std::vector<Start11Entry> entries;
    entries.reserve(values);

    for (DWORD i = 0; i < values; ++i)
    {
        std::wstring name(maxName + 2, L'\0');
        DWORD nameLen = (DWORD)name.size();
        std::vector<wchar_t> data(maxData / sizeof(wchar_t) + 2);
        DWORD dataLen = (DWORD)(data.size() * sizeof(wchar_t));
        DWORD type = 0;

        if (RegEnumValueW(key, i, name.data(), &nameLen, nullptr, &type,
                          (LPBYTE)data.data(), &dataLen) != ERROR_SUCCESS)
            continue;
        if (type != REG_SZ && type != REG_EXPAND_SZ) continue;

        std::wstring value(data.data(), dataLen / sizeof(wchar_t));
        while (!value.empty() && value.back() == L'\0') value.pop_back();
        if (value.empty()) continue;

        std::vector<std::wstring> parts;
        size_t start = 0;
        while (true)
        {
            size_t bar = value.find(L'|', start);
            parts.push_back(value.substr(start, bar == std::wstring::npos ? std::wstring::npos
                                                                         : bar - start));
            if (bar == std::wstring::npos) break;
            start = bar + 1;
        }

        Start11Entry entry;
        entry.id = parts[0];
        entry.index = (int)i;
        entry.order = (long)i;
        if (!name.empty() && iswdigit(name[0]))
            entry.index = _wtoi(name.c_str());
        if (parts.size() > 1) entry.parent = _wtoi(parts[1].c_str());
        if (parts.size() > 3) entry.col = _wtoi(parts[3].c_str());
        if (parts.size() > 4) entry.row = _wtoi(parts[4].c_str());
        if (parts.size() > 7) entry.order = _wtoi(parts[7].c_str());

        entries.push_back(std::move(entry));
    }
    RegCloseKey(key);

    if (entries.empty()) return false;

    std::vector<std::pair<long, Item>> root;

    for (const auto& entry : entries)
    {
        if (entry.parent == -1)
        {
            Item it;
            if (ResolvePinnedId(entry.id, it))
                root.emplace_back(entry.order, std::move(it));
            else
                unknown++;
            continue;
        }

        if (entry.parent != -2)
            continue;

        Item folder;
        folder.type = L"folder";
        folder.name = entry.id;
        if (!folder.name.empty() && folder.name[0] == L'$')
            folder.name.erase(0, 1);
        if (folder.name.empty())
            folder.name = L"Папка";

        std::vector<const Start11Entry*> kids;
        for (const auto& child : entries)
        {
            if (child.parent == entry.index)
                kids.push_back(&child);
        }
        std::sort(kids.begin(), kids.end(),
                  [](const Start11Entry* a, const Start11Entry* b)
                  { return (long)a->row * 1000 + a->col < (long)b->row * 1000 + b->col; });

        for (const Start11Entry* kid : kids)
        {
            Item child;
            if (ResolvePinnedId(kid->id, child))
                folder.items.push_back(std::move(child));
            else
                unknown++;
        }

        root.emplace_back(entry.order, std::move(folder));
    }

    if (root.empty()) return false;

    std::sort(root.begin(), root.end(),
              [](const std::pair<long, Item>& a, const std::pair<long, Item>& b)
              { return a.first < b.first; });

    for (auto& entry : root)
        items.push_back(std::move(entry.second));
    return true;
}

static bool ReadNativePinned(std::vector<Item>& items, int& unknown)
{
    std::string text;
    if (!ReadStartMenuPins(text))
        return false;

    json doc;
    try
    {
        doc = json::parse(text);
    }
    catch (...)
    {
        return false;
    }

    if (!doc.contains("pinnedList") || !doc["pinnedList"].is_array())
        return false;

    for (const auto& pin : doc["pinnedList"])
    {
        if (!pin.is_object())
            continue;

        // Папка «Закреплено» в нативном start2.bin.
        if (pin.value("pinType", 1) == 2 && pin.contains("items") && pin["items"].is_array())
        {
            Item folder;
            folder.type = L"folder";
            folder.name = Widen(pin.value("name", std::string()));
            if (folder.name.empty())
                folder.name = L"Папка";

            for (const auto& child : pin["items"])
            {
                if (!child.is_object()) continue;
                Item it;
                std::wstring id = Widen(child.value("id", std::string()));
                if (ResolvePinnedId(id, it))
                    folder.items.push_back(std::move(it));
                else
                    unknown++;
            }
            if (!folder.items.empty())
                items.push_back(std::move(folder));
            continue;
        }

        std::wstring id = Widen(pin.value("id", std::string()));
        if (id.empty())
            continue;

        Item it;
        if (ResolvePinnedId(id, it))
            items.push_back(std::move(it));
        else
            unknown++;
    }
    return !items.empty();
}

static PinnedStartApps LoadPinnedStartApps()
{
    PinnedStartApps result;

    if (!ReadStart11Pinned(result.items, result.unknown) &&
        !ReadNativePinned(result.items, result.unknown))
    {
        result.failed = true;
        return result;
    }

    // Одинаковые элементы — один раз.
    std::vector<Item> unique;
    for (auto& it : result.items)
    {
        bool duplicate = false;
        for (const auto& seen : unique)
        {
            if (SameItemRef(seen, it))
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            unique.push_back(std::move(it));
    }
    result.items = std::move(unique);
    return result;
}

static Item* FindChildByName(std::vector<Item>& items, const std::wstring& name)
{
    std::wstring key = Lower(name);
    for (auto& it : items)
    {
        if (Lower(it.name) == key)
            return &it;
    }
    return nullptr;
}

static int MergeTree(std::vector<Item>& dst, const std::vector<Item>& src,
                     const std::vector<Item>& root)
{
    int added = 0;
    for (const auto& srcItem : src)
    {
        if (srcItem.IsFolder())
        {
            Item* existing = FindChildByName(dst, srcItem.name);
            if (existing && existing->IsFolder())
            {
                added += MergeTree(existing->items, srcItem.items, root);
                continue;
            }
            if (existing)
                continue;
            if (ContainsItemRef(root, srcItem))
                continue;

            dst.push_back(srcItem);
            added++;
            continue;
        }

        // Не добавляем то, что уже есть где-то в лаунчере.
        if (ContainsItemRef(root, srcItem))
            continue;

        dst.push_back(srcItem);
        added++;
    }
    return added;
}

static bool SameItemIdentity(const Item& a, const Item& b)
{
    if (Lower(a.name) != Lower(b.name))
        return false;
    if (!a.aumid.empty() || !b.aumid.empty())
        return a.aumid == b.aumid;
    if (!a.path.empty() || !b.path.empty())
        return Lower(a.path) == Lower(b.path);
    return a.type == b.type && a.command == b.command;
}

static void CollectPinnedItems(const std::vector<Item>& items, std::vector<Item>& out)
{
    for (const auto& it : items)
    {
        if (it.pinned)
            out.push_back(it);
        if (it.IsFolder())
            CollectPinnedItems(it.items, out);
    }
}

static Item* FindByIdentity(std::vector<Item>& items, const Item& ref)
{
    for (auto& it : items)
    {
        if (SameItemIdentity(it, ref))
            return &it;
        if (it.IsFolder())
        {
            if (Item* found = FindByIdentity(it.items, ref))
                return found;
        }
    }
    return nullptr;
}

static void BackupConfigFile()
{
    std::wstring source = ConfigPath();
    if (!FileExists(source)) return;
    WriteTextFile(Join(ConfigDirectory(), L"config.backup.json"), Narrow(ReadTextFile(source)));
}

static void ImportStartMenu(std::vector<Item> scanned, bool replace)
{
    BackupConfigFile();

    // Указатели на элементы старого дерева больше не действительны.
    app.currentFolder = nullptr;
    app.folderStack.clear();
    app.searchMode = false;
    app.query.clear();
    app.visible.clear();
    app.selected = -1;
    app.hover = -1;

    if (replace)
    {
        std::vector<Item> pins;
        CollectPinnedItems(app.config.items, pins);

        app.config.items = std::move(scanned);

        // Закрепления сохраняем: находим тот же элемент в новом дереве,
        // а если его там нет — оставляем в корне.
        for (auto& pin : pins)
        {
            if (Item* found = FindByIdentity(app.config.items, pin))
            {
                found->pinned = true;
                found->pinOrder = pin.pinOrder;
            }
            else
            {
                app.config.items.push_back(std::move(pin));
            }
        }
    }
    else
    {
        MergeTree(app.config.items, scanned, app.config.items);
    }

    EnsureUids(app.config.items);
    SaveConfig(app.config);
    RefreshState();
}

static bool DarkPrompt(const std::wstring& title, const std::wstring& message,
                       const std::wstring& initial, bool showInput, const std::wstring& okText,
                       std::wstring& value, bool selectAll = true);

static void DeleteItem(Item* item)
{
    if (!item) return;

    std::wstring extra = item->IsFolder() && !item->items.empty()
                             ? L"\nВнутри: " + std::to_wstring(item->items.size()) +
                                   L". Они тоже будут удалены из лаунчера."
                             : L"";
    std::wstring ignored;
    if (!DarkPrompt(L"Удалить?", L"«" + item->name + L"» будет удалён из лаунчера." + extra,
                    L"", false, L"Удалить", ignored))
        return;

    auto* list = app.currentFolder ? &app.currentFolder->items : &app.config.items;
    auto it = std::find_if(list->begin(), list->end(), [&](const Item& x) { return &x == item; });
    if (it != list->end())
    {
        list->erase(it);
        if (app.currentFolder == item) app.currentFolder = nullptr;
        SaveConfig(app.config);
        RefreshState();
        SetStatus(L"Удалено.");
    }
}

static void MoveItem(Item* item, Item* targetFolder)
{
    if (!item) return;

    auto* source = app.currentFolder ? &app.currentFolder->items : &app.config.items;
    auto pos = std::find_if(source->begin(), source->end(),
                            [&](const Item& x) { return &x == item; });
    if (pos == source->end()) return;

    if (targetFolder)
    {
        if (targetFolder == item) return;
        if (&targetFolder->items == source) return;
        if (item->IsFolder() && IsInside(item, targetFolder)) return;
    }
    else if (source == &app.config.items)
    {
        return;
    }

    // Указатели на элементы вектора могут стать недействительными после
    // erase/push_back, поэтому запоминаем цели по стабильным uid.
    EnsureUids(app.config.items);
    unsigned long long targetId = targetFolder ? targetFolder->uid : 0;
    unsigned long long currentId = app.currentFolder ? app.currentFolder->uid : 0;

    Item moved = std::move(*pos);
    source->erase(pos);

    if (targetId)
    {
        if (Item* target = FindByUid(app.config.items, targetId))
            target->items.push_back(std::move(moved));
        else
            app.config.items.push_back(std::move(moved));
    }
    else
    {
        app.config.items.push_back(std::move(moved));
    }

    if (currentId)
        app.currentFolder = FindByUid(app.config.items, currentId);

    SaveConfig(app.config);
    RefreshState();
}

static void ReorderItem(Item* item, int delta)
{
    if (!item) return;
    auto* list = app.currentFolder ? &app.currentFolder->items : &app.config.items;
    auto pos = std::find_if(list->begin(), list->end(), [&](const Item& x) { return &x == item; });
    if (pos == list->end()) return;
    int idx = (int)(pos - list->begin());
    int next = idx + delta;
    if (next < 0 || next >= (int)list->size()) return;
    std::swap((*list)[idx], (*list)[next]);
    SaveConfig(app.config);
    RefreshState();
}

// ---------------------------------------------------------------------------
// Тёмные всплывающие окна: меню, диалоги, настройки
// ---------------------------------------------------------------------------
static void SetAutoStart(bool enabled);
static bool IsProcessElevated();
static void SyncAutostart();
static bool ParseHotkey(const std::wstring& text, UINT& mods, UINT& vk);
static bool TryRegisterHotkey(const std::wstring& text);
static void InitHotkey();
static void SetWinKeyHook(bool enabled);
static void EnsureWinKeyHelper();
static void ShowLauncher();
static void OpenSettings();
static void OpenAppearance();
static void OpenStartMenuImport();
static void RenameItem(Item* item);
static void DeleteItem(Item* item);

static int g_overlayOpen = 0;

static std::wstring TrimStr(std::wstring s)
{
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return {};
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

static void PaintOverlayPanel(Graphics& g, int w, int h, float radius, float margin)
{
    float s = app.scale;
    for (int i = 0; i < 4; ++i)
    {
        float inset = margin - i * 3 * s;
        if (inset < 2 * s) inset = 2 * s;
        FillRounded(g, RectF(inset, inset, w - inset * 2, h - inset * 2), radius,
                    Color(30 - i * 7, 0, 0, 0));
    }

    RectF panel(margin, margin, w - margin * 2, h - margin * 2);
    GraphicsPath path;
    AddRoundedRect(path, panel, radius);
    LinearGradientBrush bg(panel, Color(217, 11, 14, 20), Color(230, 22, 27, 40), 45.0f);
    g.FillPath(&bg, &path);
    Pen border(Color(31, 255, 255, 255), 1.0f);
    g.DrawPath(&border, &path);
}

struct Overlay
{
    HWND hwnd = nullptr;
    HDC memDC = nullptr;
    HBITMAP dib = nullptr;
    void* bits = nullptr;
    int width = 0, height = 0;
    int hover = -1;
    bool closed = false;
    bool closeOnDeactivate = false;
    bool captureMouse = false;
    bool blink = false;
    bool caretOn = true;

    virtual ~Overlay() { DestroySurface(); }
    virtual void Draw(Graphics& g) = 0;
    virtual void OnClick(int x, int y) {}
    virtual void OnMove(int x, int y) {}
    virtual void OnKey(WPARAM vk) {}
    virtual void OnChar(wchar_t ch) {}
    virtual void OnWheel(int delta) {}
    virtual bool OnDown(int x, int y) { return false; }
    virtual bool OnEscape() { return false; }

    bool Create(int w, int h, int x, int y);
    void CreateSurface();
    void ResizeSurface(int w, int h);
    void DestroySurface();
    void Paint();
    void ShowModal();
    void Close();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
};

static bool g_overlayClassRegistered = false;

bool Overlay::Create(int w, int h, int x, int y)
{
    width = w;
    height = h;

    if (!g_overlayClassRegistered)
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Overlay::WndProc;
        wc.hInstance = app.instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"FolderLauncherOverlay";
        RegisterClassExW(&wc);
        g_overlayClassRegistered = true;
    }

    hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"FolderLauncherOverlay", L"",
                           WS_POPUP, x, y, w, h, app.hwnd, nullptr, app.instance, this);
    if (!hwnd)
        return false;

    CreateSurface();

    if (blink)
        SetTimer(hwnd, 1, 530, nullptr);

    return true;
}

void Overlay::CreateSurface()
{
    HDC screen = GetDC(nullptr);
    memDC = CreateCompatibleDC(screen);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(memDC, dib);
    ReleaseDC(nullptr, screen);
}

void Overlay::ResizeSurface(int w, int h)
{
    if (!hwnd)
        return;

    RECT wr{};
    GetWindowRect(hwnd, &wr);
    DestroySurface();

    width = w;
    height = h;
    CreateSurface();
    SetWindowPos(hwnd, nullptr, wr.left, wr.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Overlay::DestroySurface()
{
    if (memDC) { DeleteDC(memDC); memDC = nullptr; }
    if (dib) { DeleteObject(dib); dib = nullptr; }
    bits = nullptr;
}

void Overlay::Close()
{
    closed = true;
    if (hwnd)
    {
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        hwnd = nullptr;
    }
}

void Overlay::Paint()
{
    if (!bits || !hwnd)
        return;

    g_textCommands.clear();

    Bitmap bmp(width, height, width * 4, PixelFormat32bppPARGB, (BYTE*)bits);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeNone);
    g.Clear(Color(0, 0, 0, 0));

    Draw(g);
    RenderQueuedTextTo(memDC, width, height);

    HDC screen = GetDC(nullptr);
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    POINT pt{ wr.left, wr.top };
    SIZE size{ width, height };
    POINT src{ 0, 0 };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(hwnd, screen, &pt, &size, memDC, &src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

void Overlay::ShowModal()
{
    if (!hwnd)
        return;

    g_overlayOpen++;
    app.suppressHide++;

    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    if (captureMouse)
        SetCapture(hwnd);
    Paint();

    MSG msg;
    while (!closed && GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (hwnd)
    {
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        hwnd = nullptr;
    }

    if (captureMouse)
        ReleaseCapture();
    app.suppressHide--;
    g_overlayOpen--;
    if (app.suppressHide == 0 && IsWindowVisible(app.hwnd))
        SetForegroundWindow(app.hwnd);
}

LRESULT CALLBACK Overlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Overlay* o = (Overlay*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (msg == WM_NCCREATE)
    {
        auto* cs = (CREATESTRUCTW*)lp;
        o = (Overlay*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)o);
        if (o) o->hwnd = hwnd;
        return TRUE;
    }

    if (!o)
        return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
        o->OnMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_LBUTTONDOWN:
        if (!o->captureMouse && !o->OnDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) &&
            GET_Y_LPARAM(lp) < (int)(70 * app.scale))
        {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        return 0;
    case WM_LBUTTONUP:
        o->OnClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE)
        {
            if (o->OnEscape())
                return 0;
            o->Close();
            return 0;
        }
        o->OnKey(wp);
        return 0;
    case WM_CHAR:
        o->OnChar((wchar_t)wp);
        return 0;
    case WM_SYSKEYDOWN:
        if (wp == VK_ESCAPE)
        {
            if (!o->OnEscape())
                o->Close();
            return 0;
        }
        o->OnKey(wp);
        return 0;
    case WM_MOUSEWHEEL:
        o->OnWheel(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_TIMER:
        if (o->blink)
        {
            o->caretOn = !o->caretOn;
            o->Paint();
        }
        return 0;
    case WM_ACTIVATE:
        if (o->closeOnDeactivate && LOWORD(wp) == WA_INACTIVE)
            o->Close();
        return 0;
    case WM_CAPTURECHANGED:
        if (o->captureMouse && !o->closed)
            o->Close();
        return 0;
    case WM_CLOSE:
        o->closed = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        o->hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

struct TextEditor
{
    std::wstring text;
    int caret = 0;
    bool selectAll = false;

    void Set(std::wstring v)
    {
        text = std::move(v);
        caret = (int)text.size();
        selectAll = !text.empty();
    }
    void Insert(wchar_t ch)
    {
        if (selectAll) { text.clear(); caret = 0; selectAll = false; }
        text.insert(text.begin() + caret, ch);
        caret++;
    }
    void Backspace()
    {
        if (selectAll) { text.clear(); caret = 0; selectAll = false; return; }
        if (caret > 0) { text.erase(caret - 1, 1); caret--; }
    }
    void DeleteForward()
    {
        if (selectAll) { text.clear(); caret = 0; selectAll = false; return; }
        if (caret < (int)text.size()) text.erase(caret, 1);
    }
    void Left()
    {
        if (selectAll) { caret = 0; selectAll = false; }
        else if (caret > 0) caret--;
    }
    void Right()
    {
        if (selectAll) { caret = (int)text.size(); selectAll = false; }
        else if (caret < (int)text.size()) caret++;
    }
};

static void DrawInputField(Graphics& g, const RectF& r, TextEditor& editor, bool focused, bool caretOn,
                           Font& font)
{
    float s = app.scale;
    FillRounded(g, r, 10 * s, Color(18, 255, 255, 255));
    StrokeRounded(g, r, 10 * s, focused ? Accent() : Color(38, 255, 255, 255), 1.0f);

    float padX = 12 * s;
    RectF tr(r.X + padX, r.Y, r.Width - padX * 2, r.Height);
    DrawText(g, editor.text, font, tr, TextColor(), StringAlignmentNear, false);

    if (focused && caretOn)
    {
        std::wstring prefix = editor.text.substr(0, (size_t)editor.caret);
        float cx = tr.X + MeasureTextWidth(prefix, font) + 1 * s;
        float cy = r.Y + r.Height * 0.22f;
        Pen caret(Accent(), 1.5f * s);
        g.DrawLine(&caret, PointF(cx, cy), PointF(cx, r.GetBottom() - r.Height * 0.22f));
    }
}

static void DrawGhostButton(Graphics& g, const RectF& r, const std::wstring& text, Font& font, bool hot)
{
    float s = app.scale;
    FillRounded(g, r, 10 * s, hot ? Color(40, 255, 255, 255) : Color(18, 255, 255, 255));
    StrokeRounded(g, r, 10 * s, Color(38, 255, 255, 255), 1.0f);
    DrawText(g, text, font, r, TextColor(), StringAlignmentCenter);
}

static void DrawPrimaryButton(Graphics& g, const RectF& r, const std::wstring& text, Font& font, bool hot)
{
    float s = app.scale;
    FillRounded(g, r, 10 * s, hot ? Color(255, 166, 181, 255) : Accent());
    DrawText(g, text, font, r, Color(255, 11, 14, 20), StringAlignmentCenter);
}

struct MenuEntry
{
    std::wstring text;
    bool separator = false;
    bool disabled = false;
    bool danger = false;
    std::function<void()> action;
    std::vector<MenuEntry> children;
};

struct MenuOverlay : Overlay
{
    std::vector<MenuEntry> entries;
    std::vector<int> open;

    struct Level
    {
        std::vector<MenuEntry>* items = nullptr;
        std::vector<RECT> rects;
        int x = 0, w = 0, h = 0;
    };
    std::vector<Level> levels;
    std::function<void()> pending;
    int margin = 0;
    int hoverLevel = -1;
    int hoverIndex = -1;

    int LevelWidth(std::vector<MenuEntry>& items)
    {
        float s = app.scale;
        FontFamily family(L"Segoe UI Variable Text");
        Font f(&family, 13 * s, FontStyleRegular, UnitPixel);
        float maxText = 0;
        for (auto& e : items)
            if (!e.separator)
                maxText = std::max(maxText, MeasureTextWidth(e.text, f));
        int w = (int)std::lround(maxText + 46 * s);
        return std::max(w, (int)std::lround(190 * s));
    }

    int LevelHeight(std::vector<MenuEntry>& items)
    {
        float s = app.scale;
        float h = 12 * s;
        for (auto& e : items)
            h += e.separator ? 9 * s : 34 * s;
        return (int)std::lround(h);
    }

    void Rebuild()
    {
        float s = app.scale;
        margin = (int)std::lround(10 * s);
        levels.clear();

        std::vector<MenuEntry>* items = &entries;
        int x = margin;
        int maxH = 0;

        for (int depth = 0;; ++depth)
        {
            Level lv;
            lv.items = items;
            lv.w = LevelWidth(*items);
            lv.h = LevelHeight(*items);
            lv.x = x;

            float pad = 6 * s;
            float y = margin + pad;
            for (auto& e : *items)
            {
                float ih = e.separator ? 9 * s : 34 * s;
                lv.rects.push_back({ (LONG)(x + pad), (LONG)y, (LONG)(x + lv.w - pad),
                                     (LONG)(y + ih) });
                y += ih;
            }
            maxH = std::max(maxH, lv.h);
            levels.push_back(std::move(lv));

            if (depth < (int)open.size())
            {
                int idx = open[depth];
                if (idx >= 0 && idx < (int)items->size() && !(*items)[idx].children.empty())
                {
                    items = &(*items)[idx].children;
                    x += levels.back().w + 1;
                    continue;
                }
                open.resize(depth);
            }
            break;
        }

        int newW = levels.back().x + levels.back().w + margin;
        int newH = margin + maxH + margin;

        if (hwnd)
        {
            if (newW != width || newH != height)
            {
                ResizeSurface(newW, newH);

                RECT wr{};
                GetWindowRect(hwnd, &wr);
                POINT p{ wr.left, wr.top };
                HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                GetMonitorInfoW(mon, &mi);

                int nx = wr.left, ny = wr.top;
                if (nx + width > mi.rcWork.right) nx = mi.rcWork.right - width;
                if (ny + height > mi.rcWork.bottom) ny = mi.rcWork.bottom - height;
                if (nx < mi.rcWork.left) nx = mi.rcWork.left;
                if (ny < mi.rcWork.top) ny = mi.rcWork.top;
                if (nx != wr.left || ny != wr.top)
                    SetWindowPos(hwnd, nullptr, nx, ny, width, height,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        else
        {
            width = newW;
            height = newH;
        }
    }

    void Draw(Graphics& g) override
    {
        float s = app.scale;
        FontFamily family(L"Segoe UI Variable Text");
        Font itemFont(&family, 13 * s, FontStyleRegular, UnitPixel);
        FontFamily glyphFamily(L"Segoe MDL2 Assets");
        Font chevron(&glyphFamily, 11 * s, FontStyleRegular, UnitPixel);

        for (int l = 0; l < (int)levels.size(); ++l)
        {
            Level& L = levels[l];

            for (int i = 0; i < 3; ++i)
            {
                float inset = (float)margin - i * 2 * s;
                if (inset < 1) inset = 1;
                FillRounded(g, RectF((REAL)L.x + inset, inset, (REAL)L.w - inset * 2,
                                     (REAL)L.h - inset * 2),
                            12 * s, Color(24 - i * 7, 0, 0, 0));
            }

            RectF panel((REAL)L.x, (REAL)margin, (REAL)L.w, (REAL)L.h);
            GraphicsPath path;
            AddRoundedRect(path, panel, 12 * s);
            SolidBrush bg(Color(242, 15, 19, 28));
            g.FillPath(&bg, &path);
            Pen border(Color(38, 255, 255, 255), 1.0f);
            g.DrawPath(&border, &path);

            for (size_t i = 0; i < L.items->size(); ++i)
            {
                const auto& e = (*L.items)[i];
                RECT rc = L.rects[i];

                if (e.separator)
                {
                    Pen line(Color(31, 255, 255, 255), 1.0f);
                    g.DrawLine(&line, PointF((float)L.x + 8 * s, (float)rc.top),
                               PointF((float)(L.x + L.w) - 8 * s, (float)rc.top));
                    continue;
                }

                RectF ir((REAL)rc.left, (REAL)rc.top, (REAL)(rc.right - rc.left),
                         (REAL)(rc.bottom - rc.top));
                if (l == hoverLevel && (int)i == hoverIndex && !e.disabled)
                    FillRounded(g, RectF(ir.X + 2 * s, ir.Y + 2 * s, ir.Width - 4 * s,
                                         ir.Height - 4 * s),
                                8 * s, Color(31, 255, 255, 255));

                Color col = e.disabled ? Color(150, 147, 160, 184)
                                        : e.danger ? Color(255, 255, 122, 138)
                                                   : TextColor();
                DrawText(g, e.text, itemFont,
                         RectF(ir.X + 12 * s, ir.Y, ir.Width - 36 * s, ir.Height), col);

                if (!e.children.empty())
                    DrawGlyph(g, L"\uE76C", chevron,
                              RectF(ir.GetRight() - 22 * s, ir.Y, 14 * s, ir.Height), Muted());
            }
        }
    }

    MenuEntry* EntryAt(int x, int y, int& level)
    {
        for (int l = 0; l < (int)levels.size(); ++l)
        {
            Level& L = levels[l];
            if (x < L.x || x >= L.x + L.w) continue;
            for (size_t i = 0; i < L.rects.size(); ++i)
            {
                RECT& r = L.rects[i];
                if (y >= r.top && y < r.bottom)
                {
                    level = l;
                    return &(*L.items)[i];
                }
            }
            level = l;
            return nullptr;
        }
        level = -1;
        return nullptr;
    }

    void OnMove(int x, int y) override
    {
        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            if (hoverLevel != -1)
            {
                hoverLevel = -1;
                hoverIndex = -1;
                open.clear();
                Rebuild();
                Paint();
            }
            return;
        }

        int level = -1;
        MenuEntry* e = EntryAt(x, y, level);
        int index = -1;
        if (e && level >= 0)
            index = (int)(e - levels[level].items->data());

        bool changed = false;

        if (e && !e->separator && !e->disabled && !e->children.empty())
        {
            std::vector<int> path(open.begin(), open.begin() + std::min((size_t)level, open.size()));
            path.resize(level);
            path.push_back(index);
            if (path != open)
            {
                open = path;
                changed = true;
            }
        }
        else if ((int)open.size() > level && level >= 0)
        {
            open.resize(level);
            changed = true;
        }

        if (changed)
            Rebuild();

        if (changed || level != hoverLevel || index != hoverIndex)
        {
            hoverLevel = level;
            hoverIndex = index;
            Paint();
        }
    }

    void OnClick(int x, int y) override
    {
        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            Close();
            return;
        }

        int level = -1;
        MenuEntry* e = EntryAt(x, y, level);
        if (!e)
        {
            Close();
            return;
        }
        if (e->separator || e->disabled)
            return;

        if (!e->children.empty())
        {
            int index = (int)(e - levels[level].items->data());
            open.resize(level);
            open.push_back(index);
            Rebuild();
            Paint();
            return;
        }

        pending = e->action;
        Close();
    }
};

static void RunDarkMenu(std::vector<MenuEntry> entries, int panelX, int panelY)
{
    if (entries.empty())
        return;

    MenuOverlay menu;
    menu.entries = std::move(entries);
    menu.Rebuild();

    POINT pt{ panelX, panelY };
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    int pw = menu.width - menu.margin * 2;
    int ph = menu.height - menu.margin * 2;
    if (panelX + pw > mi.rcWork.right) panelX = mi.rcWork.right - pw;
    if (panelY + ph > mi.rcWork.bottom) panelY = mi.rcWork.bottom - ph;
    if (panelX < mi.rcWork.left) panelX = mi.rcWork.left;
    if (panelY < mi.rcWork.top) panelY = mi.rcWork.top;

    menu.closeOnDeactivate = false;
    menu.captureMouse = true;
    if (!menu.Create(menu.width, menu.height, panelX - menu.margin, panelY - menu.margin))
        return;

    menu.ShowModal();
    if (menu.pending)
        menu.pending();
}

struct PromptOverlay : Overlay
{
    std::wstring title;
    std::wstring message;
    std::wstring okText;
    bool showInput = true;
    TextEditor editor;
    bool ok = false;

    RECT inputRect{}, okRect{}, cancelRect{};
    float contentX = 0, contentW = 0;
    float titleY = 0, messageY = 0, buttonsY = 0;
    int messageLines = 0;

    void Build()
    {
        float s = app.scale;
        int W = (int)std::lround(440 * s);
        contentX = 46 * s;
        contentW = W - contentX * 2;

        FontFamily family(L"Segoe UI Variable Text");
        Font msgFont(&family, 13 * s, FontStyleRegular, UnitPixel);
        messageLines = message.empty() ? 0 : (int)WrapText(message, msgFont, contentW).size();

        float outer = 22 * s;
        float innerTop = 22 * s;
        float innerBottom = 22 * s;
        float titleH = 25 * s;
        float lineH = 19 * s;
        float inputH = showInput ? 40 * s : 0;
        float buttonH = 38 * s;

        titleY = outer + innerTop;
        messageY = titleY + titleH + (messageLines > 0 ? 8 * s : 0);
        float inputY = messageY + messageLines * lineH + (showInput ? 18 * s : 0);
        buttonsY = inputY + inputH + 22 * s;

        int H = (int)std::lround(buttonsY + buttonH + innerBottom + outer);
        width = W;
        height = H;

        FontFamily fam2(L"Segoe UI Variable Text");
        Font btnFont(&fam2, 13 * s, FontStyleBold, UnitPixel);
        float okW = std::max(76 * s, MeasureTextWidth(okText, btnFont) + 32 * s);
        float cancelW = std::max(76 * s, MeasureTextWidth(L"Отмена", btnFont) + 32 * s);
        float bx = W - outer - 24 * s;
        okRect = { (LONG)(bx - okW), (LONG)buttonsY, (LONG)bx, (LONG)(buttonsY + buttonH) };
        cancelRect = { (LONG)(bx - okW - 8 * s - cancelW), (LONG)buttonsY,
                       (LONG)(bx - okW - 8 * s), (LONG)(buttonsY + buttonH) };

        inputRect = { (LONG)contentX, (LONG)inputY, (LONG)(contentX + contentW),
                      (LONG)(inputY + inputH) };
    }

    void Draw(Graphics& g) override
    {
        float s = app.scale;
        PaintOverlayPanel(g, width, height, 18 * s, 22 * s);

        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");

        Font titleFont(&displayFamily, 19 * s, FontStyleBold, UnitPixel);
        DrawText(g, title, titleFont, RectF(contentX, titleY, contentW, 25 * s), TextColor());

        if (messageLines > 0)
        {
            Font msgFont(&family, 13 * s, FontStyleRegular, UnitPixel);
            auto lines = WrapText(message, msgFont, contentW);
            for (size_t i = 0; i < lines.size(); ++i)
                DrawText(g, lines[i], msgFont,
                         RectF(contentX, messageY + i * 19 * s, contentW, 19 * s), Muted());
        }

        if (showInput)
        {
            Font inputFont(&family, 14 * s, FontStyleRegular, UnitPixel);
            DrawInputField(g, RectF((REAL)inputRect.left, (REAL)inputRect.top,
                                    (REAL)(inputRect.right - inputRect.left),
                                    (REAL)(inputRect.bottom - inputRect.top)),
                           editor, true, caretOn, inputFont);
        }

        Font btnFont(&family, 13 * s, FontStyleBold, UnitPixel);
        DrawGhostButton(g, RectF((REAL)cancelRect.left, (REAL)cancelRect.top,
                                 (REAL)(cancelRect.right - cancelRect.left),
                                 (REAL)(cancelRect.bottom - cancelRect.top)),
                        L"Отмена", btnFont, hover == 100);
        DrawPrimaryButton(g, RectF((REAL)okRect.left, (REAL)okRect.top,
                                   (REAL)(okRect.right - okRect.left),
                                   (REAL)(okRect.bottom - okRect.top)),
                          okText, btnFont, hover == 101);
    }

    void OnMove(int x, int y) override
    {
        int h = -1;
        RECT* rects[] = { &cancelRect, &okRect };
        for (int i = 0; i < 2; ++i)
        {
            RECT& rc = *rects[i];
            if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom)
                h = 100 + i;
        }
        if (h != hover)
        {
            hover = h;
            Paint();
        }
    }

    void OnClick(int x, int y) override
    {
        if (x >= okRect.left && x < okRect.right && y >= okRect.top && y < okRect.bottom)
        {
            ok = true;
            Close();
            return;
        }
        if (x >= cancelRect.left && x < cancelRect.right && y >= cancelRect.top &&
            y < cancelRect.bottom)
        {
            Close();
            return;
        }
        if (showInput)
        {
            // ставим каретку по клику
            float s = app.scale;
            FontFamily family(L"Segoe UI Variable Text");
            Font font(&family, 14 * s, FontStyleRegular, UnitPixel);
            float local = (float)x - (float)inputRect.left - 12 * s;
            int best = 0;
            float bestDist = 1e9f;
            for (int i = 0; i <= (int)editor.text.size(); ++i)
            {
                float w = MeasureTextWidth(editor.text.substr(0, i), font);
                float d = std::fabs(w - local);
                if (d < bestDist) { bestDist = d; best = i; }
            }
            editor.caret = best;
            editor.selectAll = false;
            caretOn = true;
            Paint();
        }
    }

    void OnKey(WPARAM vk) override
    {
        if (vk == VK_RETURN) { ok = true; Close(); return; }
        if (!showInput) return;
        switch (vk)
        {
        case VK_BACK: editor.Backspace(); break;
        case VK_DELETE: editor.DeleteForward(); break;
        case VK_LEFT: editor.Left(); break;
        case VK_RIGHT: editor.Right(); break;
        case VK_HOME: editor.caret = 0; editor.selectAll = false; break;
        case VK_END: editor.caret = (int)editor.text.size(); editor.selectAll = false; break;
        }
        caretOn = true;
        Paint();
    }

    void OnChar(wchar_t ch) override
    {
        if (!showInput) return;
        if (ch >= 32 && ch != 127)
        {
            editor.Insert(ch);
            caretOn = true;
            Paint();
        }
    }
};

static bool DarkPrompt(const std::wstring& title, const std::wstring& message,
                       const std::wstring& initial, bool showInput, const std::wstring& okText,
                       std::wstring& value, bool selectAll)
{
    PromptOverlay dlg;
    dlg.title = title;
    dlg.message = message;
    dlg.showInput = showInput;
    dlg.okText = okText;
    dlg.blink = showInput;
    dlg.editor.Set(initial);
    if (!selectAll)
    {
        dlg.editor.selectAll = false;
        dlg.editor.caret = (int)dlg.editor.text.size();
    }
    dlg.Build();

    RECT orc{};
    GetWindowRect(app.hwnd, &orc);
    int x = orc.left + ((orc.right - orc.left) - dlg.width) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - dlg.height) / 2;
    ClampToWorkArea(x, y, dlg.width, dlg.height);

    if (!dlg.Create(dlg.width, dlg.height, x, y))
        return false;

    dlg.ShowModal();
    value = dlg.editor.text;
    return dlg.ok;
}

// ---------------------------------------------------------------------------
// Обновления с GitHub
// ---------------------------------------------------------------------------
static const wchar_t* kAppVersion = L"1.1.5";
static const wchar_t* kLatestReleaseApi =
    L"https://api.github.com/repos/Korovay4ik/FolderLauncher/releases/latest";

struct UpdateInfo
{
    std::wstring version;
    std::wstring url;
};

enum class UpdateStatus
{
    Failed,
    UpToDate,
    Available
};

static bool HttpGet(const std::wstring& url, std::vector<unsigned char>& body)
{
    body.clear();

    HINTERNET session = WinHttpOpen(L"FolderLauncher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;

    WinHttpSetTimeouts(session, 3000, 3000, 5000, 8000);

    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = (DWORD)-1;
    parts.dwHostNameLength = (DWORD)-1;
    parts.dwUrlPathLength = (DWORD)-1;
    parts.dwExtraInfoLength = (DWORD)-1;

    bool ok = false;
    HINTERNET conn = nullptr;
    HINTERNET req = nullptr;

    do
    {
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
            break;

        std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (parts.dwExtraInfoLength > 0)
            path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

        conn = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
        if (!conn) break;

        req = WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                 WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (!req) break;

        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(req, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
        WinHttpAddRequestHeaders(req, L"User-Agent: FolderLauncher\r\nAccept: application/json",
                                 (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

        if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
            break;
        if (!WinHttpReceiveResponse(req, nullptr))
            break;

        DWORD status = 0, statusSize = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                            WINHTTP_NO_HEADER_INDEX);
        if (status != 200)
            break;

        for (;;)
        {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(req, &available))
                break;
            if (available == 0)
            {
                ok = true;
                break;
            }

            size_t oldSize = body.size();
            body.resize(oldSize + available);
            DWORD read = 0;
            if (!WinHttpReadData(req, body.data() + oldSize, available, &read))
                break;
            body.resize(oldSize + read);
            if (read == 0)
                break;
        }
    } while (false);

    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

static int CompareVersion(const std::wstring& a, const std::wstring& b)
{
    auto parts = [](const std::wstring& text)
    {
        std::vector<int> result;
        size_t i = 0;
        while (i < text.size())
        {
            if (!iswdigit(text[i]))
            {
                ++i;
                continue;
            }
            int value = 0;
            while (i < text.size() && iswdigit(text[i]))
            {
                value = value * 10 + (text[i] - L'0');
                ++i;
            }
            result.push_back(value);
        }
        return result;
    };

    std::vector<int> va = parts(a);
    std::vector<int> vb = parts(b);
    size_t count = std::max(va.size(), vb.size());
    for (size_t i = 0; i < count; ++i)
    {
        int x = i < va.size() ? va[i] : 0;
        int y = i < vb.size() ? vb[i] : 0;
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

static UpdateStatus CheckForUpdate(UpdateInfo& info)
{
    std::vector<unsigned char> body;
    if (!HttpGet(kLatestReleaseApi, body))
        return UpdateStatus::Failed;

    json doc;
    try
    {
        doc = json::parse(std::string(body.begin(), body.end()));
    }
    catch (...)
    {
        return UpdateStatus::Failed;
    }

    if (doc.value("draft", false) || doc.value("prerelease", false))
        return UpdateStatus::Failed;

    std::wstring tag = Widen(doc.value("tag_name", std::string()));
    if (tag.empty())
        return UpdateStatus::Failed;
    if (CompareVersion(tag, kAppVersion) <= 0)
        return UpdateStatus::UpToDate;

    if (!doc.contains("assets") || !doc["assets"].is_array())
        return UpdateStatus::Failed;

    for (const auto& asset : doc["assets"])
    {
        std::string name = asset.value("name", std::string());
        if (Lower(Widen(name)) != L"folderlauncher.exe")
            continue;

        std::wstring url = Widen(asset.value("browser_download_url", std::string()));
        if (url.empty())
            continue;

        info.version = tag;
        info.url = url;
        return UpdateStatus::Available;
    }
    return UpdateStatus::Failed;
}

static std::wstring TempDirectory()
{
    wchar_t buffer[MAX_PATH]{};
    DWORD length = GetTempPathW(MAX_PATH, buffer);
    return length > 0 ? std::wstring(buffer) : L"C:\\Windows\\Temp";
}

static std::wstring EscapePowerShell(const std::wstring& text)
{
    std::wstring result;
    for (wchar_t c : text)
    {
        if (c == L'\'')
            result += L"''";
        else
            result += c;
    }
    return result;
}

static bool StartSelfUpdate(const UpdateInfo& info)
{
    std::vector<unsigned char> data;
    if (!HttpGet(info.url, data) || data.size() < 200 * 1024)
        return false;

    std::wstring temp = TempDirectory();
    std::wstring newExe = Join(temp, L"FolderLauncher-update.exe");
    FILE* file = _wfopen(newExe.c_str(), L"wb");
    if (!file) return false;
    bool written = fwrite(data.data(), 1, data.size(), file) == data.size();
    fclose(file);
    if (!written) return false;

    std::wstring exe = ExePath();
    DWORD pid = GetCurrentProcessId();
    std::wstring script = Join(temp, L"FolderLauncher-update.ps1");

    std::wstring text;
    text += L"$ErrorActionPreference = 'SilentlyContinue'\r\n";
    text += L"$target = Get-Process -Id " + std::to_wstring(pid) +
            L" -ErrorAction SilentlyContinue\r\n";
    text += L"while ($target) { Start-Sleep -Milliseconds 300; $target = Get-Process -Id " +
            std::to_wstring(pid) + L" -ErrorAction SilentlyContinue }\r\n";
    text += L"for ($i = 0; $i -lt 30; $i++) {\r\n";
    text += L"  try { Copy-Item -LiteralPath '" + EscapePowerShell(newExe) +
            L"' -Destination '" + EscapePowerShell(exe) + L"' -Force -ErrorAction Stop; break }\r\n";
    text += L"  catch { Start-Sleep -Milliseconds 300 }\r\n";
    text += L"}\r\n";
    text += L"Start-Process -FilePath '" + EscapePowerShell(exe) + L"'\r\n";
    text += L"Remove-Item -LiteralPath $MyInvocation.MyCommand.Path -Force\r\n";

    WriteTextFile(script, "\xEF\xBB\xBF" + Narrow(text));

    std::wstring command = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
                           script + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process))
        return false;

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

static void StartAutoUpdateCheck()
{
    if (!app.config.autoUpdate)
        return;

    HWND hwnd = app.hwnd;
    std::thread([hwnd]()
    {
        UpdateInfo info;
        if (CheckForUpdate(info) == UpdateStatus::Available && StartSelfUpdate(info))
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }).detach();
}

struct AppearanceOverlay : Overlay
{
    int iconSize = 62;
    int tileWidth = 126;
    int tileHeight = 124;
    int gridColumns = 0;
    int gridRows = 0;
    bool saved = false;

    RECT minusRects[5]{};
    RECT plusRects[5]{};
    RECT resetRect{}, cancelRect{}, doneRect{}, previewRect{};
    float contentX = 0, contentW = 0;
    float titleY = 0, subtitleY = 0, previewY = 0, previewH = 0;
    float rowY[5]{}, hintY = 0, footerY = 0;
    int hintLines = 0;

    void Build()
    {
        float s = app.scale;
        int W = (int)std::lround(480 * s);
        contentX = 46 * s;
        contentW = W - contentX * 2;

        FontFamily family(L"Segoe UI Variable Text");

        float outer = 18 * s, innerTop = 18 * s, innerBottom = 18 * s;
        titleY = outer + innerTop;
        subtitleY = titleY + 26 * s + 2 * s;

        previewY = subtitleY + 18 * s + 12 * s;
        previewH = 70 * s;
        previewRect = { (LONG)contentX, (LONG)previewY, (LONG)(contentX + contentW),
                        (LONG)(previewY + previewH) };

        float y = previewY + previewH + 10 * s;
        for (int i = 0; i < 5; ++i)
        {
            rowY[i] = y;
            y += 38 * s + 6 * s;
        }

        hintY = y + 4 * s;
        footerY = y + 10 * s;

        Font btn(&family, 13 * s, FontStyleBold, UnitPixel);
        float doneW = std::max(92 * s, MeasureTextWidth(L"Готово", btn) + 30 * s);
        float cancelW = std::max(84 * s, MeasureTextWidth(L"Отмена", btn) + 30 * s);
        float resetW = std::max(96 * s, MeasureTextWidth(L"Сбросить", btn) + 30 * s);
        float bx = W - outer - 24 * s;
        doneRect = { (LONG)(bx - doneW), (LONG)footerY, (LONG)bx, (LONG)(footerY + 38 * s) };
        cancelRect = { (LONG)(bx - doneW - 8 * s - cancelW), (LONG)footerY,
                       (LONG)(bx - doneW - 8 * s), (LONG)(footerY + 38 * s) };
        resetRect = { (LONG)contentX, (LONG)footerY, (LONG)(contentX + resetW),
                      (LONG)(footerY + 38 * s) };

        for (int i = 0; i < 5; ++i)
        {
            minusRects[i] = { (LONG)(contentX + contentW - 150 * s), (LONG)rowY[i],
                              (LONG)(contentX + contentW - 116 * s), (LONG)(rowY[i] + 34 * s) };
            plusRects[i] = { (LONG)(contentX + contentW - 34 * s), (LONG)rowY[i],
                             (LONG)(contentX + contentW), (LONG)(rowY[i] + 34 * s) };
        }

        width = W;
        height = (int)std::lround(footerY + 38 * s + innerBottom + outer);
    }

    void DrawStepper(Graphics& g, int index, const wchar_t* label, const std::wstring& value, bool canPlus)
    {
        float s = app.scale;
        FontFamily family(L"Segoe UI Variable Text");
        Font labelFont(&family, 13 * s, FontStyleRegular, UnitPixel);
        Font valueFont(&family, 14 * s, FontStyleBold, UnitPixel);
        Font glyph(&family, 16 * s, FontStyleBold, UnitPixel);

        DrawText(g, label, labelFont,
                 RectF(contentX, rowY[index] + 7 * s, contentW - 160 * s, 24 * s), TextColor());

        RectF minus((REAL)minusRects[index].left, (REAL)minusRects[index].top,
                    (REAL)(minusRects[index].right - minusRects[index].left),
                    (REAL)(minusRects[index].bottom - minusRects[index].top));
        RectF plus((REAL)plusRects[index].left, (REAL)plusRects[index].top,
                   (REAL)(plusRects[index].right - plusRects[index].left),
                   (REAL)(plusRects[index].bottom - plusRects[index].top));

        FillRounded(g, minus, 8 * s, Color(18, 255, 255, 255));
        StrokeRounded(g, minus, 8 * s, hover == 100 + index ? Accent() : Color(40, 255, 255, 255), 1.0f);
        DrawText(g, L"−", glyph, minus, TextColor(), StringAlignmentCenter);

        FillRounded(g, plus, 8 * s, Color(18, 255, 255, 255));
        StrokeRounded(g, plus, 8 * s, canPlus ? (hover == 110 + index ? Accent() : Color(40, 255, 255, 255))
                                             : Color(20, 255, 255, 255), 1.0f);
        DrawText(g, L"+", glyph, plus, canPlus ? TextColor() : Dim(), StringAlignmentCenter);

        DrawText(g, value, valueFont,
                 RectF(minus.GetRight() + 4 * s, rowY[index] + 7 * s,
                       plus.X - minus.GetRight() - 8 * s, 24 * s),
                 TextColor(), StringAlignmentCenter);
    }

    void DrawPreview(Graphics& g)
    {
        float s = app.scale;
        RectF box((REAL)previewRect.left, (REAL)previewRect.top,
                  (REAL)(previewRect.right - previewRect.left),
                  (REAL)(previewRect.bottom - previewRect.top));
        FillRounded(g, box, 12 * s, Color(10, 255, 255, 255));
        StrokeRounded(g, box, 12 * s, Color(30, 255, 255, 255), 1.0f);

        float rawW = std::max(40, tileWidth) * s;
        float rawH = std::max(40, tileHeight) * s;
        float gap = 10 * s;

        float maxW = (box.Width - 16 * s - gap) / 2.0f;
        float maxH = box.Height - 8 * s;
        float scale = 1.0f;
        if (rawW > maxW) scale = maxW / rawW;
        if (rawH * scale > maxH) scale = std::min(scale, maxH / rawH);
        scale = std::clamp(scale, 0.3f, 1.0f);

        float tw = rawW * scale;
        float th = rawH * scale;
        float gapS = gap * scale;
        float isz = iconSize * s * scale;

        int available = std::min(2, (int)app.visible.size());
        if (available <= 0)
            return;

        float totalW = available * tw + (available - 1) * gapS;
        float x = box.X + (box.Width - totalW) / 2;
        float y = box.Y + (box.Height - th) / 2;

        FontFamily family(L"Segoe UI Variable Text");
        Font label(&family, 12.5f * s, FontStyleRegular, UnitPixel);

        for (int i = 0; i < available; ++i)
        {
            Item* src = app.visible[i];
            RectF tile(x + i * (tw + gapS), y, tw, th);
            FillRounded(g, tile, 14 * s * scale, Color(24, 255, 255, 255));

            float pad = 10 * s * scale;
            RectF icon(tile.X + (tw - isz) / 2, tile.Y + pad, isz, isz);

            if (!src->icon)
                src->icon = GetIconFor(*src);

            if (src->icon)
                g.DrawImage(src->icon.get(), RectF(icon.X + 2 * s * scale, icon.Y + 2 * s * scale,
                                                   icon.Width - 4 * s * scale, icon.Height - 4 * s * scale),
                            0, 0, (REAL)src->icon->GetWidth(), (REAL)src->icon->GetHeight(), UnitPixel);
            else
                FillRounded(g, icon, 12 * s * scale, Color(60, 142, 160, 255));

            if (!src->name.empty())
                DrawText(g, src->name, label,
                         RectF(tile.X + 2 * s, tile.Y + pad + isz + 3 * s, tw - 4 * s, 18 * s),
                         TextColor(), StringAlignmentCenter);
        }
    }

    void ApplyLive()
    {
        app.config.iconSize = iconSize;
        app.config.tileWidth = tileWidth;
        app.config.tileHeight = tileHeight;
        app.config.gridColumns = gridColumns;
        app.config.gridRows = gridRows;

        int count = (int)app.visible.size();
        if (count <= 0) count = (int)app.config.items.size();
        ApplyLayout(count, app.currentFolder != nullptr && !app.searchMode, true);
        Render();
    }

    void Draw(Graphics& g) override
    {
        float s = app.scale;
        PaintOverlayPanel(g, width, height, 18 * s, 22 * s);

        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");
        Font title(&displayFamily, 20 * s, FontStyleBold, UnitPixel);
        Font subtitle(&family, 12.5f * s, FontStyleRegular, UnitPixel);
        Font small(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        Font btn(&family, 13 * s, FontStyleBold, UnitPixel);

        DrawText(g, L"Оформление", title, RectF(contentX, titleY, contentW, 26 * s), TextColor());
        DrawText(g, L"Размеры иконок и плиток", subtitle,
                 RectF(contentX, subtitleY, contentW, 18 * s), Muted());

        DrawPreview(g);

        DrawStepper(g, 0, L"Размер иконок", std::to_wstring(iconSize), true);
        DrawStepper(g, 1, L"Ширина плитки", std::to_wstring(tileWidth), true);
        DrawStepper(g, 2, L"Высота плитки", std::to_wstring(tileHeight), true);
        DrawStepper(g, 3, L"Колонок в сетке", gridColumns == 0 ? L"Авто" : std::to_wstring(gridColumns), true);
        DrawStepper(g, 4, L"Строк в сетке", gridRows == 0 ? L"Авто" : std::to_wstring(gridRows), true);

        DrawGhostButton(g, RectF((REAL)resetRect.left, (REAL)resetRect.top,
                                 (REAL)(resetRect.right - resetRect.left),
                                 (REAL)(resetRect.bottom - resetRect.top)),
                        L"Сбросить", btn, hover == 120);
        DrawGhostButton(g, RectF((REAL)cancelRect.left, (REAL)cancelRect.top,
                                 (REAL)(cancelRect.right - cancelRect.left),
                                 (REAL)(cancelRect.bottom - cancelRect.top)),
                        L"Отмена", btn, hover == 121);
        DrawPrimaryButton(g, RectF((REAL)doneRect.left, (REAL)doneRect.top,
                                   (REAL)(doneRect.right - doneRect.left),
                                   (REAL)(doneRect.bottom - doneRect.top)),
                          L"Готово", btn, hover == 122);
    }

    bool In(RECT r, int x, int y) const
    {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    void OnMove(int x, int y) override
    {
        int h = -1;
        for (int i = 0; i < 5; ++i)
        {
            if (In(minusRects[i], x, y)) h = 100 + i;
            else if (In(plusRects[i], x, y)) h = 110 + i;
        }
        if (In(resetRect, x, y)) h = 120;
        else if (In(cancelRect, x, y)) h = 121;
        else if (In(doneRect, x, y)) h = 122;

        if (h != hover)
        {
            hover = h;
            Paint();
        }
    }

    void OnClick(int x, int y) override
    {
        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            Close();
            return;
        }

        for (int i = 0; i < 5; ++i)
        {
            if (In(minusRects[i], x, y)) { Step(i, -1); return; }
            if (In(plusRects[i], x, y)) { Step(i, +1); return; }
        }

        if (In(resetRect, x, y))
        {
            iconSize = 62;
            tileWidth = 126;
            tileHeight = 124;
            gridColumns = 0;
            gridRows = 0;
            ApplyLive();
            Paint();
            return;
        }
        if (In(cancelRect, x, y)) { Close(); return; }
        if (In(doneRect, x, y))
        {
            saved = true;
            SaveConfig(app.config);
            Close();
        }
    }

    void Step(int index, int delta)
    {
        if (index == 0)
        {
            iconSize = std::clamp(iconSize + delta * 4, 32, 96);
            tileWidth = std::max(tileWidth, iconSize + 28);
            tileHeight = std::max(tileHeight, iconSize + 44);
        }
        else if (index == 1)
        {
            tileWidth = std::clamp(tileWidth + delta * 6, std::max(96, iconSize + 28), 200);
        }
        else if (index == 2)
        {
            tileHeight = std::clamp(tileHeight + delta * 6, std::max(96, iconSize + 44), 200);
        }
        else if (index == 3)
        {
            gridColumns = std::clamp(gridColumns + delta, 0, 32);
        }
        else
        {
            gridRows = std::clamp(gridRows + delta, 0, 32);
        }

        // Сетка не должна вылезать за экран.
        RECT work{};
        CursorWorkArea(work);
        int maxCols = MaxGridColumnsForWork(work, tileWidth);
        int widthDip = std::max(620, std::max(1, gridColumns) * (tileWidth + 2) + 96);
        int maxRows = MaxGridRowsForWork(work, widthDip, tileHeight);
        gridColumns = std::min(gridColumns, maxCols);
        gridRows = std::min(gridRows, maxRows);

        ApplyLive();
        Paint();
    }
};

static void OpenAppearance()
{
    int oldIcon = app.config.iconSize;
    int oldTileWidth = app.config.tileWidth;
    int oldTileHeight = app.config.tileHeight;
    int oldGridColumns = app.config.gridColumns;
    int oldGridRows = app.config.gridRows;

    AppearanceOverlay dlg;
    dlg.iconSize = IconSizeDip();
    dlg.tileWidth = TileWidthDip();
    dlg.tileHeight = TileHeightDip();
    dlg.gridColumns = app.config.gridColumns;
    dlg.gridRows = app.config.gridRows;

    RECT work{};
    CursorWorkArea(work);
    int maxCols = MaxGridColumnsForWork(work, dlg.tileWidth);
    dlg.gridColumns = std::min(dlg.gridColumns, maxCols);
    int widthDip = std::max(620, std::max(1, dlg.gridColumns) * (dlg.tileWidth + 2) + 96);
    dlg.gridRows = std::min(dlg.gridRows, MaxGridRowsForWork(work, widthDip, dlg.tileHeight));

    dlg.Build();

    RECT orc{};
    GetWindowRect(app.hwnd, &orc);
    int x = orc.left + ((orc.right - orc.left) - dlg.width) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - dlg.height) / 2;
    ClampToWorkArea(x, y, dlg.width, dlg.height);

    if (dlg.Create(dlg.width, dlg.height, x, y))
        dlg.ShowModal();

    if (!dlg.saved)
    {
        app.config.iconSize = oldIcon;
        app.config.tileWidth = oldTileWidth;
        app.config.tileHeight = oldTileHeight;
        app.config.gridColumns = oldGridColumns;
        app.config.gridRows = oldGridRows;

        int count = (int)app.visible.size();
        if (count <= 0) count = (int)app.config.items.size();
        ApplyLayout(count, app.currentFolder != nullptr && !app.searchMode, true);
        Render();
    }
}

struct SettingsOverlay : Overlay
{
    TextEditor hotkey;
    bool autostart = false;
    bool autoUpdate = true;
    bool winKey = false;
    bool runAsAdmin = false;
    std::wstring position = L"center";
    bool hotkeyFocused = true;
    bool capturing = false;
    std::wstring hotkeyBackup;
    std::wstring error;
    std::wstring updateStatus;

    RECT hotkeyRect{}, checkBoxRect{}, checkRowRect{}, openRect{}, pathRect{};
    RECT saveRect{}, cancelRect{}, closeRect{}, importRect{};
    RECT updateBoxRect{}, updateRowRect{}, checkUpdateRect{};
    RECT winKeyBoxRect{}, winKeyRowRect{};
    RECT adminBoxRect{}, adminRowRect{};
    RECT posRects[6]{};
    RECT appearanceRect{};
    float contentX = 0, contentW = 0;
    float colW = 0, leftX = 0, rightX = 0, subtitleY = 0;
    float titleY = 0, hotkeyLabelY = 0, hintY = 0, checkY = 0, winKeyY = 0;
    float adminY = 0, adminHintY = 0;
    float posLabelY = 0, posY = 0, appearanceLabelY = 0, appearanceY = 0;
    float importLabelY = 0, importHintY = 0;
    float updateLabelY = 0, updateCheckY = 0, updateButtonY = 0, updateStatusY = 0;
    float configLabelY = 0, pathY = 0, errorY = 0, footerY = 0;
    int hintLines = 0, errorLines = 0, importHintLines = 0, updateStatusLines = 0, adminHintLines = 0;

    void Build()
    {
        float s = app.scale;
        int W = (int)std::lround(620 * s);
        contentX = 36 * s;
        contentW = W - contentX * 2;

        float colGap = 20 * s;
        colW = (contentW - colGap) / 2;
        leftX = contentX;
        rightX = contentX + colW + colGap;

        FontFamily family(L"Segoe UI Variable Text");
        Font small(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        Font errFont(&family, 12 * s, FontStyleRegular, UnitPixel);
        Font btnFont(&family, 13 * s, FontStyleBold, UnitPixel);

        std::wstring hint = L"Нажмите на поле и нажмите нужную комбинацию.";
        std::wstring importHint = L"Приложения из раздела «Закреплено».";
        std::wstring adminHint = L"Служебный процесс с правами администратора; лаунчер и программы остаются обычными.";
        hintLines = (int)WrapText(hint, small, colW).size();
        importHintLines = (int)WrapText(importHint, small, colW).size();
        adminHintLines = (int)WrapText(adminHint, small, colW - 28 * s).size();
        updateStatusLines = updateStatus.empty() ? 0 : (int)WrapText(updateStatus, small, colW).size();
        errorLines = error.empty() ? 0 : (int)WrapText(error, errFont, contentW).size();

        float outer = 22 * s, innerTop = 20 * s, innerBottom = 20 * s;
        titleY = outer + innerTop;
        subtitleY = titleY + 26 * s + 2 * s;
        float top = subtitleY + 18 * s + 18 * s;

        // Левая колонка: основное, положение, оформление.
        hotkeyLabelY = top;
        float fieldY = hotkeyLabelY + 18 * s + 8 * s;
        hotkeyRect = { (LONG)leftX, (LONG)fieldY, (LONG)(leftX + colW), (LONG)(fieldY + 40 * s) };
        hintY = fieldY + 40 * s + 6 * s;
        checkY = hintY + hintLines * 16 * s + 14 * s;

        checkBoxRect = { (LONG)leftX, (LONG)checkY, (LONG)(leftX + 18 * s), (LONG)(checkY + 18 * s) };
        checkRowRect = { (LONG)leftX, (LONG)(checkY - 2 * s), (LONG)(leftX + colW),
                         (LONG)(checkY + 20 * s) };

        winKeyY = checkY + 22 * s + 6 * s;
        winKeyBoxRect = { (LONG)leftX, (LONG)winKeyY, (LONG)(leftX + 18 * s),
                          (LONG)(winKeyY + 18 * s) };
        winKeyRowRect = { (LONG)leftX, (LONG)(winKeyY - 2 * s), (LONG)(leftX + colW),
                          (LONG)(winKeyY + 20 * s) };

        adminY = winKeyY + 22 * s + 10 * s;
        adminBoxRect = { (LONG)leftX, (LONG)adminY, (LONG)(leftX + 18 * s),
                         (LONG)(adminY + 18 * s) };
        adminRowRect = { (LONG)leftX, (LONG)(adminY - 2 * s), (LONG)(leftX + colW),
                         (LONG)(adminY + 20 * s) };
        adminHintY = adminY + 22 * s + 2 * s;

        posLabelY = adminHintY + adminHintLines * 16 * s + 14 * s;
        float posY1 = posLabelY + 18 * s + 8 * s;
        float btnGap = 6 * s;
        float w3 = (colW - btnGap * 2) / 3;
        float w2 = (colW - btnGap) / 2;
        posRects[0] = { (LONG)leftX, (LONG)posY1, (LONG)(leftX + w3), (LONG)(posY1 + 34 * s) };
        posRects[1] = { (LONG)(leftX + w3 + btnGap), (LONG)posY1,
                        (LONG)(leftX + 2 * w3 + btnGap), (LONG)(posY1 + 34 * s) };
        posRects[2] = { (LONG)(leftX + 2 * (w3 + btnGap)), (LONG)posY1,
                        (LONG)(leftX + colW), (LONG)(posY1 + 34 * s) };
        float posY2 = posY1 + 34 * s + 6 * s;
        posRects[3] = { (LONG)leftX, (LONG)posY2, (LONG)(leftX + w3), (LONG)(posY2 + 34 * s) };
        posRects[4] = { (LONG)(leftX + w3 + btnGap), (LONG)posY2,
                        (LONG)(leftX + 2 * w3 + btnGap), (LONG)(posY2 + 34 * s) };
        posRects[5] = { (LONG)(leftX + 2 * (w3 + btnGap)), (LONG)posY2,
                        (LONG)(leftX + colW), (LONG)(posY2 + 34 * s) };

        // Правая колонка: импорт, обновления, оформление.
        importLabelY = top;
        float importY = importLabelY + 18 * s + 8 * s;
        importRect = { (LONG)rightX, (LONG)importY, (LONG)(rightX + colW),
                       (LONG)(importY + 38 * s) };
        importHintY = importY + 38 * s + 6 * s;

        updateLabelY = importHintY + importHintLines * 16 * s + 16 * s;
        updateCheckY = updateLabelY + 18 * s + 8 * s;
        updateBoxRect = { (LONG)rightX, (LONG)updateCheckY, (LONG)(rightX + 18 * s),
                          (LONG)(updateCheckY + 18 * s) };
        updateRowRect = { (LONG)rightX, (LONG)(updateCheckY - 2 * s), (LONG)(rightX + colW),
                          (LONG)(updateCheckY + 20 * s) };
        updateButtonY = updateCheckY + 20 * s + 8 * s;
        checkUpdateRect = { (LONG)rightX, (LONG)updateButtonY, (LONG)(rightX + colW),
                            (LONG)(updateButtonY + 38 * s) };
        updateStatusY = updateButtonY + 38 * s + 6 * s;

        appearanceLabelY = updateStatusY + updateStatusLines * 16 * s + 16 * s;
        appearanceY = appearanceLabelY + 18 * s + 8 * s;
        appearanceRect = { (LONG)rightX, (LONG)appearanceY, (LONG)(rightX + colW),
                           (LONG)(appearanceY + 38 * s) };

        // Конфигурация — широкой строкой внизу, чтобы путь был виден целиком.
        float leftBottom = (float)posRects[5].bottom;
        float rightBottom = (float)appearanceRect.bottom;
        configLabelY = std::max(leftBottom, rightBottom) + 16 * s;
        pathY = configLabelY + 18 * s + 8 * s;

        float openW = MeasureTextWidth(L"Открыть", btnFont) + 28 * s;
        pathRect = { (LONG)contentX, (LONG)pathY,
                     (LONG)(contentX + contentW - openW - 8 * s),
                     (LONG)(pathY + 34 * s) };
        openRect = { (LONG)(contentX + contentW - openW), (LONG)pathY,
                     (LONG)(contentX + contentW), (LONG)(pathY + 34 * s) };

        float contentBottom = (float)pathRect.bottom;
        errorY = contentBottom + 12 * s;
        footerY = (errorLines > 0 ? errorY + errorLines * 17 * s + 8 * s : contentBottom) + 14 * s;

        float saveW = std::max(96 * s, MeasureTextWidth(L"Сохранить", btnFont) + 32 * s);
        float cancelW = std::max(84 * s, MeasureTextWidth(L"Отмена", btnFont) + 32 * s);
        float bx = W - outer - 26 * s;
        saveRect = { (LONG)(bx - saveW), (LONG)footerY, (LONG)bx, (LONG)(footerY + 38 * s) };
        cancelRect = { (LONG)(bx - saveW - 8 * s - cancelW), (LONG)footerY,
                       (LONG)(bx - saveW - 8 * s), (LONG)(footerY + 38 * s) };

        closeRect = { (LONG)(W - outer - 26 * s - 34 * s), (LONG)(titleY - 4 * s),
                      (LONG)(W - outer - 26 * s), (LONG)(titleY + 30 * s) };

        width = W;
        height = (int)std::lround(footerY + 38 * s + innerBottom + outer);
    }

    void Draw(Graphics& g) override
    {
        float s = app.scale;
        PaintOverlayPanel(g, width, height, 18 * s, 22 * s);

        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");

        Font titleFont(&displayFamily, 20 * s, FontStyleBold, UnitPixel);
        Font subtitleFont(&family, 12.5f * s, FontStyleRegular, UnitPixel);
        Font labelFont(&family, 13 * s, FontStyleBold, UnitPixel);
        Font hintFont(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        Font inputFont(&family, 14 * s, FontStyleRegular, UnitPixel);
        Font btnFont(&family, 13 * s, FontStyleBold, UnitPixel);
        Font smallFont(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        Font errFont(&family, 12 * s, FontStyleRegular, UnitPixel);

        DrawText(g, L"Настройки", titleFont, RectF(contentX, titleY, contentW, 26 * s), TextColor());
        DrawText(g, L"Горячая клавиша, вид, импорт и обновления", subtitleFont,
                 RectF(contentX, subtitleY, contentW, 18 * s), Muted());

        Font closeFont(&family, 15 * s, FontStyleRegular, UnitPixel);
        FontFamily glyphFamily(L"Segoe MDL2 Assets");
        Font closeGlyph(&glyphFamily, 15 * s, FontStyleRegular, UnitPixel);
        DrawGlyph(g, L"\uE711", closeGlyph,
                  RectF((REAL)closeRect.left, (REAL)closeRect.top,
                        (REAL)(closeRect.right - closeRect.left),
                        (REAL)(closeRect.bottom - closeRect.top)),
                  hover == 100 ? TextColor() : Muted());

        DrawText(g, L"Горячая клавиша", labelFont,
                 RectF(leftX, hotkeyLabelY, colW, 18 * s), TextColor());
        DrawInputField(g, RectF((REAL)hotkeyRect.left, (REAL)hotkeyRect.top,
                                (REAL)(hotkeyRect.right - hotkeyRect.left),
                                (REAL)(hotkeyRect.bottom - hotkeyRect.top)),
                       hotkey, hotkeyFocused && !capturing, caretOn, inputFont);

        if (capturing)
            DrawText(g, L"Нажмите комбинацию…", inputFont,
                     RectF((REAL)hotkeyRect.left + 12 * s, (REAL)hotkeyRect.top,
                           (REAL)(hotkeyRect.right - hotkeyRect.left) - 24 * s,
                           (REAL)(hotkeyRect.bottom - hotkeyRect.top)),
                     Dim(), StringAlignmentNear, false);

        std::wstring hint = L"Нажмите на поле и нажмите нужную комбинацию.";
        auto hintWrapped = WrapText(hint, hintFont, colW);
        for (size_t i = 0; i < hintWrapped.size(); ++i)
            DrawText(g, hintWrapped[i], hintFont,
                     RectF(leftX, hintY + i * 16 * s, colW, 16 * s), Dim());

        RectF box((REAL)checkBoxRect.left, (REAL)checkBoxRect.top,
                  (REAL)(checkBoxRect.right - checkBoxRect.left),
                  (REAL)(checkBoxRect.bottom - checkBoxRect.top));
        FillRounded(g, box, 5 * s, autostart ? Color(46, 142, 160, 255) : Color(20, 255, 255, 255));
        StrokeRounded(g, box, 5 * s, autostart ? Accent() : Color(51, 255, 255, 255), 1.0f);
        if (autostart)
            DrawGlyph(g, L"\uE73E", closeGlyph,
                      RectF(box.X, box.Y, box.Width, box.Height), Accent());
        DrawText(g, L"Запускать вместе с Windows", inputFont,
                 RectF(box.GetRight() + 10 * s, checkY - 2 * s, colW - 28 * s, 22 * s), TextColor());

        RectF winBox((REAL)winKeyBoxRect.left, (REAL)winKeyBoxRect.top,
                     (REAL)(winKeyBoxRect.right - winKeyBoxRect.left),
                     (REAL)(winKeyBoxRect.bottom - winKeyBoxRect.top));
        FillRounded(g, winBox, 5 * s, winKey ? Color(46, 142, 160, 255) : Color(20, 255, 255, 255));
        StrokeRounded(g, winBox, 5 * s, winKey ? Accent() : Color(51, 255, 255, 255), 1.0f);
        if (winKey)
            DrawGlyph(g, L"\uE73E", closeGlyph,
                      RectF(winBox.X, winBox.Y, winBox.Width, winBox.Height), Accent());
        DrawText(g, L"Перехватывать клавишу Win", inputFont,
                 RectF(winBox.GetRight() + 10 * s, winKeyY - 2 * s, colW - 28 * s, 22 * s),
                 TextColor());

        RectF adminBox((REAL)adminBoxRect.left, (REAL)adminBoxRect.top,
                       (REAL)(adminBoxRect.right - adminBoxRect.left),
                       (REAL)(adminBoxRect.bottom - adminBoxRect.top));
        FillRounded(g, adminBox, 5 * s,
                    runAsAdmin ? Color(46, 142, 160, 255) : Color(20, 255, 255, 255));
        StrokeRounded(g, adminBox, 5 * s,
                      runAsAdmin ? Accent() : Color(51, 255, 255, 255), 1.0f);
        if (runAsAdmin)
            DrawGlyph(g, L"\uE73E", closeGlyph,
                      RectF(adminBox.X, adminBox.Y, adminBox.Width, adminBox.Height), Accent());
        DrawText(g, L"Перехват Win в играх", inputFont,
                 RectF(adminBox.GetRight() + 10 * s, adminY - 2 * s, colW - 28 * s, 22 * s),
                 TextColor());

        {
            auto wrapped = WrapText(L"Служебный процесс с правами администратора; лаунчер и программы остаются обычными.",
                                    hintFont, colW - 28 * s);
            for (size_t i = 0; i < wrapped.size(); ++i)
                DrawText(g, wrapped[i], hintFont,
                         RectF(leftX + 28 * s, adminHintY + i * 16 * s, colW - 28 * s, 16 * s),
                         Dim());
        }

        DrawText(g, L"Положение окна", labelFont,
                 RectF(leftX, posLabelY, colW, 18 * s), TextColor());

        {
            static const wchar_t* labels[6] = { L"Центр", L"Сверху", L"Снизу", L"Слева", L"Справа", L"Кастом" };
            static const wchar_t* values[5] = { L"center", L"top", L"bottom", L"left", L"right" };
            Font posFont(&family, 12.5f * s, FontStyleBold, UnitPixel);
            for (int i = 0; i < 6; ++i)
            {
                RectF rect((REAL)posRects[i].left, (REAL)posRects[i].top,
                           (REAL)(posRects[i].right - posRects[i].left),
                           (REAL)(posRects[i].bottom - posRects[i].top));
                bool selected = (i == 5) ? position == L"custom" : position == values[i];
                if (selected)
                    DrawPrimaryButton(g, rect, labels[i], posFont, hover == 110 + i);
                else
                    DrawGhostButton(g, rect, labels[i], posFont, hover == 110 + i);
            }
        }

        DrawText(g, L"Меню «Пуск»", labelFont,
                 RectF(rightX, importLabelY, colW, 18 * s), TextColor());

        DrawGhostButton(g, RectF((REAL)importRect.left, (REAL)importRect.top,
                                 (REAL)(importRect.right - importRect.left),
                                 (REAL)(importRect.bottom - importRect.top)),
                        L"Импортировать из меню «Пуск»…", btnFont, hover == 104);

        {
            std::wstring importHint = L"Приложения из раздела «Закреплено».";
            auto wrapped = WrapText(importHint, hintFont, colW);
            for (size_t i = 0; i < wrapped.size(); ++i)
                DrawText(g, wrapped[i], hintFont,
                         RectF(rightX, importHintY + i * 16 * s, colW, 16 * s), Dim());
        }

        DrawText(g, L"Обновления", labelFont,
                 RectF(rightX, updateLabelY, colW, 18 * s), TextColor());

        RectF updateBox((REAL)updateBoxRect.left, (REAL)updateBoxRect.top,
                        (REAL)(updateBoxRect.right - updateBoxRect.left),
                        (REAL)(updateBoxRect.bottom - updateBoxRect.top));
        FillRounded(g, updateBox, 5 * s,
                    autoUpdate ? Color(46, 142, 160, 255) : Color(20, 255, 255, 255));
        StrokeRounded(g, updateBox, 5 * s,
                      autoUpdate ? Accent() : Color(51, 255, 255, 255), 1.0f);
        if (autoUpdate)
            DrawGlyph(g, L"\uE73E", closeGlyph,
                      RectF(updateBox.X, updateBox.Y, updateBox.Width, updateBox.Height), Accent());

        DrawText(g, L"Обновляться автоматически", inputFont,
                 RectF(updateBox.GetRight() + 10 * s, updateCheckY - 2 * s,
                       colW - 28 * s, 22 * s), TextColor());

        DrawGhostButton(g, RectF((REAL)checkUpdateRect.left, (REAL)checkUpdateRect.top,
                                 (REAL)(checkUpdateRect.right - checkUpdateRect.left),
                                 (REAL)(checkUpdateRect.bottom - checkUpdateRect.top)),
                        L"Проверить обновления", btnFont, hover == 105);

        if (updateStatusLines > 0)
        {
            auto lines = WrapText(updateStatus, smallFont, colW);
            for (size_t i = 0; i < lines.size(); ++i)
                DrawText(g, lines[i], smallFont,
                         RectF(rightX, updateStatusY + i * 16 * s, colW, 16 * s), Muted());
        }

        DrawText(g, L"Оформление", labelFont,
                 RectF(rightX, appearanceLabelY, colW, 18 * s), TextColor());
        DrawGhostButton(g, RectF((REAL)appearanceRect.left, (REAL)appearanceRect.top,
                                 (REAL)(appearanceRect.right - appearanceRect.left),
                                 (REAL)(appearanceRect.bottom - appearanceRect.top)),
                        L"Размер иконок и плиток…", btnFont, hover == 106);

        DrawText(g, L"Конфигурация", labelFont,
                 RectF(contentX, configLabelY, contentW, 18 * s), TextColor());

        RectF path((REAL)pathRect.left, (REAL)pathRect.top,
                   (REAL)(pathRect.right - pathRect.left),
                   (REAL)(pathRect.bottom - pathRect.top));
        FillRounded(g, path, 8 * s, Color(14, 255, 255, 255));
        StrokeRounded(g, path, 8 * s, Color(31, 255, 255, 255), 1.0f);
        DrawText(g, ConfigPath(), smallFont,
                 RectF(path.X + 10 * s, path.Y, path.Width - 20 * s, path.Height), Muted());

        DrawGhostButton(g, RectF((REAL)openRect.left, (REAL)openRect.top,
                                 (REAL)(openRect.right - openRect.left),
                                 (REAL)(openRect.bottom - openRect.top)),
                        L"Открыть", btnFont, hover == 101);

        if (errorLines > 0)
        {
            auto errWrapped = WrapText(error, errFont, contentW);
            for (size_t i = 0; i < errWrapped.size(); ++i)
                DrawText(g, errWrapped[i], errFont,
                         RectF(contentX, errorY + i * 17 * s, contentW, 17 * s),
                         Color(255, 255, 122, 138));
        }

        DrawGhostButton(g, RectF((REAL)cancelRect.left, (REAL)cancelRect.top,
                                 (REAL)(cancelRect.right - cancelRect.left),
                                 (REAL)(cancelRect.bottom - cancelRect.top)),
                        L"Отмена", btnFont, hover == 102);
        DrawPrimaryButton(g, RectF((REAL)saveRect.left, (REAL)saveRect.top,
                                   (REAL)(saveRect.right - saveRect.left),
                                   (REAL)(saveRect.bottom - saveRect.top)),
                          L"Сохранить", btnFont, hover == 103);
    }

    bool In(RECT r, int x, int y) const
    {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    bool OnDown(int x, int y) override
    {
        return In(closeRect, x, y);
    }

    void OnMove(int x, int y) override
    {
        int h = -1;
        if (In(closeRect, x, y)) h = 100;
        else if (In(openRect, x, y)) h = 101;
        else if (In(cancelRect, x, y)) h = 102;
        else if (In(saveRect, x, y)) h = 103;
        else if (In(importRect, x, y)) h = 104;
        else if (In(checkUpdateRect, x, y)) h = 105;
        else if (In(appearanceRect, x, y)) h = 106;
        else
        {
            for (int i = 0; i < 6; ++i)
            {
                if (In(posRects[i], x, y))
                {
                    h = 110 + i;
                    break;
                }
            }
        }
        if (h != hover)
        {
            hover = h;
            Paint();
        }
    }

    void OnClick(int x, int y) override
    {
        if (capturing)
        {
            if (In(hotkeyRect, x, y))
            {
                hotkey.text.clear();
                hotkey.caret = 0;
                hotkey.selectAll = false;
                error.clear();
                Paint();
                return;
            }

            capturing = false;
            hotkey.Set(hotkeyBackup);
            hotkey.selectAll = false;
            error.clear();
        }

        if (In(closeRect, x, y) || In(cancelRect, x, y)) { Close(); return; }
        if (In(saveRect, x, y)) { Apply(); return; }
        if (In(openRect, x, y))
        {
            ShellExecuteW(nullptr, L"open", ConfigPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
        if (In(checkRowRect, x, y)) { autostart = !autostart; Paint(); return; }
        if (In(winKeyRowRect, x, y)) { winKey = !winKey; Paint(); return; }
        if (In(adminRowRect, x, y)) { runAsAdmin = !runAsAdmin; Paint(); return; }
        for (int i = 0; i < 6; ++i)
        {
            if (!In(posRects[i], x, y)) continue;

            if (i == 5)
            {
                app.positioning = true;
                Close();
                ShowLauncher();
                ForceForegroundWindow(app.hwnd);
                Render();
                return;
            }

            static const wchar_t* values[5] = { L"center", L"top", L"bottom", L"left", L"right" };
            position = values[i];
            Paint();
            return;
        }
        if (In(updateRowRect, x, y)) { autoUpdate = !autoUpdate; Paint(); return; }
        if (In(checkUpdateRect, x, y)) { RunUpdateCheck(); return; }
        if (In(appearanceRect, x, y))
        {
            OpenAppearance();
            if (hwnd)
            {
                SetForegroundWindow(hwnd);
                SetFocus(hwnd);
                Paint();
            }
            return;
        }
        if (In(importRect, x, y))
        {
            OpenStartMenuImport();
            if (hwnd)
            {
                SetForegroundWindow(hwnd);
                SetFocus(hwnd);
                Paint();
            }
            return;
        }
        if (In(hotkeyRect, x, y))
        {
            hotkeyFocused = true;
            capturing = true;
            hotkeyBackup = hotkey.text;
            hotkey.text.clear();
            hotkey.caret = 0;
            hotkey.selectAll = false;
            error.clear();
            Paint();
            return;
        }
    }

    void CaptureKey(UINT vk)
    {
        switch (vk)
        {
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
            return;
        }

        auto down = [](int key)
        {
            return (GetKeyState(key) & 0x8000) != 0 || (GetAsyncKeyState(key) & 0x8000) != 0;
        };

        UINT mods = 0;
        if (down(VK_CONTROL)) mods |= MOD_CONTROL;
        if (down(VK_MENU)) mods |= MOD_ALT;
        if (down(VK_SHIFT)) mods |= MOD_SHIFT;
        if (down(VK_LWIN) || down(VK_RWIN)) mods |= MOD_WIN;

        std::wstring token;
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
            token.assign(1, (wchar_t)vk);
        else if (vk == VK_SPACE) token = L"Space";
        else if (vk == VK_TAB) token = L"Tab";
        else if (vk == VK_OEM_3) token = L"`";
        else if (vk >= VK_F1 && vk <= VK_F24)
        {
            wchar_t name[8]{};
            swprintf_s(name, L"F%d", (int)(vk - VK_F1 + 1));
            token = name;
        }

        if (token.empty())
            return;

        if (mods == 0 && !(vk >= VK_F1 && vk <= VK_F24))
        {
            error = L"Добавьте модификатор: Ctrl, Alt, Shift или Win.";
            int oldH = height;
            Build();
            if (height != oldH)
                ResizeSurface(width, height);
            Paint();
            return;
        }

        std::wstring text;
        if (mods & MOD_CONTROL) text += L"Ctrl+";
        if (mods & MOD_ALT) text += L"Alt+";
        if (mods & MOD_SHIFT) text += L"Shift+";
        if (mods & MOD_WIN) text += L"Win+";
        text += token;

        hotkey.Set(text);
        hotkey.selectAll = false;
        capturing = false;
        error.clear();

        int oldH = height;
        Build();
        if (height != oldH)
            ResizeSurface(width, height);
        Paint();
    }

    bool OnEscape() override
    {
        if (!capturing)
            return false;

        capturing = false;
        hotkey.Set(hotkeyBackup);
        hotkey.selectAll = false;
        error.clear();
        Paint();
        return true;
    }

    void OnKey(WPARAM vk) override
    {
        if (capturing)
        {
            CaptureKey((UINT)vk);
            return;
        }
        if (vk == VK_RETURN)
            Apply();
    }

    void OnChar(wchar_t) override
    {
    }

    void ShowError(const std::wstring& text)
    {
        error = text;
        int oldH = height;
        Build();
        if (height != oldH)
            ResizeSurface(width, height);
        Paint();
    }

    void Relayout()
    {
        int oldH = height;
        Build();
        if (height != oldH)
            ResizeSurface(width, height);
        Paint();
    }

    void RunUpdateCheck()
    {
        updateStatus = L"Проверяем обновления…";
        Relayout();

        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        UpdateInfo info;
        UpdateStatus status = CheckForUpdate(info);
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));

        if (status == UpdateStatus::UpToDate)
        {
            updateStatus = L"У вас последняя версия.";
            Relayout();
            return;
        }
        if (status == UpdateStatus::Failed)
        {
            updateStatus = L"Не удалось проверить обновления.";
            Relayout();
            return;
        }

        updateStatus = L"Доступна версия " + info.version + L".";
        Relayout();

        std::wstring unused;
        if (!DarkPrompt(L"Обновление",
                        L"Установить версию " + info.version + L" и перезапустить лаунчер?",
                        L"", false, L"Установить", unused))
            return;

        updateStatus = L"Скачивание обновления…";
        Relayout();

        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        bool started = StartSelfUpdate(info);
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));

        if (!started)
        {
            updateStatus = L"Не удалось скачать обновление.";
            Relayout();
            return;
        }

        app.config.autoUpdate = autoUpdate;
        SaveConfig(app.config);
        Close();
        if (app.hwnd)
            PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
    }

    void Apply()
    {
        std::wstring value = TrimStr(hotkey.text);
        if (value.empty())
        {
            ShowError(L"Введите комбинацию, например Alt+Space.");
            return;
        }

        UINT mods = 0, vk = 0;
        if (!ParseHotkey(value, mods, vk))
        {
            ShowError(L"Неверный формат. Примеры: Alt+Space, Ctrl+Alt+Space, Ctrl+Shift+Space.");
            return;
        }

        if (!app.activeHotkey.empty())
        {
            UnregisterHotKey(app.hwnd, HOTKEY_ID);
            app.activeHotkey.clear();
        }

        if (!RegisterHotKey(app.hwnd, HOTKEY_ID, mods, vk))
        {
            if (!TryRegisterHotkey(app.config.hotkey))
                InitHotkey();
            ShowError(L"Не удалось зарегистрировать горячую клавишу — возможно, комбинация занята.");
            return;
        }

        app.activeHotkey = value;
        app.config.hotkey = value;
        app.config.position = position;
        app.config.startWithWindows = autostart;
        app.config.autoUpdate = autoUpdate;
        app.config.winKey = winKey;
        app.config.runAsAdmin = runAsAdmin;
        SyncAutostart();
        SaveConfig(app.config);
        CenterOnCursorMonitor();
        Close();
        EnsureWinKeyHelper();
    }
};

static void OpenSettings()
{
    SettingsOverlay dlg;
    dlg.hotkey.Set(app.config.hotkey);
    dlg.hotkeyFocused = true;
    dlg.autostart = app.config.startWithWindows;
    dlg.autoUpdate = app.config.autoUpdate;
    dlg.winKey = app.config.winKey;
    dlg.runAsAdmin = app.config.runAsAdmin;
    dlg.position = app.config.position;
    dlg.updateStatus = L"Версия " + std::wstring(kAppVersion);
    dlg.Build();

    RECT orc{};
    GetWindowRect(app.hwnd, &orc);
    int x = orc.left + ((orc.right - orc.left) - dlg.width) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - dlg.height) / 2;
    ClampToWorkArea(x, y, dlg.width, dlg.height);

    if (dlg.Create(dlg.width, dlg.height, x, y))
        dlg.ShowModal();
}

static void AddStoreApp(const StoreAppEntry& a)
{
    Item it;
    it.type = L"aumid";
    it.name = a.name;
    it.aumid = a.aumid;

    auto* list = app.currentFolder ? &app.currentFolder->items : &app.config.items;
    list->push_back(std::move(it));
    SaveConfig(app.config);
    RefreshState();
}

struct AppPickerOverlay : Overlay
{
    std::vector<StoreAppEntry> apps;
    std::vector<int> filtered;
    std::unordered_map<std::wstring, std::shared_ptr<Bitmap>> pickerIcons;
    TextEditor queryEditor;
    int selected = 0;
    int scroll = 0;
    int rowsVisible = 8;
    bool ok = false;
    StoreAppEntry chosen;

    RECT searchRect{}, listRect{}, cancelRect{};
    float contentX = 0, contentW = 0;
    float titleY = 0, subtitleY = 0, searchY = 0, listTop = 0, footerY = 0;

    void Build()
    {
        float s = app.scale;
        int W = (int)std::lround(560 * s);
        int H = (int)std::lround(600 * s);
        contentX = 46 * s;
        contentW = W - contentX * 2;

        float outer = 22 * s;
        float innerTop = 20 * s;
        float innerBottom = 20 * s;

        titleY = outer + innerTop;
        subtitleY = titleY + 26 * s + 2 * s;
        searchY = subtitleY + 18 * s + 12 * s;
        searchRect = { (LONG)contentX, (LONG)searchY, (LONG)(contentX + contentW),
                       (LONG)(searchY + 40 * s) };

        float footerH = 38 * s;
        footerY = H - outer - innerBottom - footerH;
        listTop = searchY + 40 * s + 12 * s;
        listRect = { (LONG)contentX, (LONG)listTop, (LONG)(contentX + contentW),
                     (LONG)(footerY - 12 * s) };

        rowsVisible = std::max(1, (int)((listRect.bottom - listRect.top) / (40 * s)));

        FontFamily family(L"Segoe UI Variable Text");
        Font btn(&family, 13 * s, FontStyleBold, UnitPixel);
        float cw = std::max(84 * s, MeasureTextWidth(L"Отмена", btn) + 32 * s);
        cancelRect = { (LONG)(contentX + contentW - cw), (LONG)footerY,
                       (LONG)(contentX + contentW), (LONG)(footerY + footerH) };

        width = W;
        height = H;
    }

    std::shared_ptr<Bitmap> PickerIcon(const std::wstring& aumid)
    {
        auto f = pickerIcons.find(aumid);
        if (f != pickerIcons.end())
            return f->second;
        auto full = LoadAumidIcon(aumid);
        auto thumb = full ? DownscaleIcon(full.get(), 36) : nullptr;
        pickerIcons[aumid] = thumb;
        return thumb;
    }

    void EnsureVisible()
    {
        if (selected < scroll) scroll = selected;
        if (selected >= scroll + rowsVisible) scroll = selected - rowsVisible + 1;
        int maxScroll = std::max(0, (int)filtered.size() - rowsVisible);
        if (scroll > maxScroll) scroll = maxScroll;
        if (scroll < 0) scroll = 0;
    }

    void Refilter()
    {
        filtered.clear();
        std::wstring q = Lower(queryEditor.text);
        for (int i = 0; i < (int)apps.size(); ++i)
        {
            if (q.empty() || Lower(apps[i].name).find(q) != std::wstring::npos)
                filtered.push_back(i);
        }
        if (selected >= (int)filtered.size())
            selected = filtered.empty() ? 0 : (int)filtered.size() - 1;
        if (selected < 0) selected = 0;
        EnsureVisible();
    }

    void Draw(Graphics& g) override
    {
        float s = app.scale;
        PaintOverlayPanel(g, width, height, 18 * s, 22 * s);

        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");
        FontFamily glyphFamily(L"Segoe MDL2 Assets");

        Font title(&displayFamily, 19 * s, FontStyleBold, UnitPixel);
        Font subtitle(&family, 12 * s, FontStyleRegular, UnitPixel);
        Font input(&family, 14 * s, FontStyleRegular, UnitPixel);
        Font rowFont(&family, 13 * s, FontStyleRegular, UnitPixel);
        Font btn(&family, 13 * s, FontStyleBold, UnitPixel);
        Font small(&family, 11.5f * s, FontStyleRegular, UnitPixel);

        DrawText(g, L"Добавить приложение", title, RectF(contentX, titleY, contentW, 26 * s),
                 TextColor());
        DrawText(g, L"Установленные в Windows", subtitle,
                 RectF(contentX, subtitleY, contentW, 18 * s), Muted());

        RectF sr((REAL)searchRect.left, (REAL)searchRect.top,
                 (REAL)(searchRect.right - searchRect.left),
                 (REAL)(searchRect.bottom - searchRect.top));
        FillRounded(g, sr, 10 * s, Color(18, 255, 255, 255));
        StrokeRounded(g, sr, 10 * s, Accent(), 1.0f);

        Font glyph(&glyphFamily, 14 * s, FontStyleRegular, UnitPixel);
        DrawGlyph(g, L"\uE721", glyph, RectF(sr.X + 10 * s, sr.Y, 22 * s, sr.Height), Muted());

        float textX = sr.X + 36 * s;
        RectF tr(textX, sr.Y, sr.Width - 46 * s, sr.Height);
        if (queryEditor.text.empty())
            DrawText(g, L"Поиск приложения", input, tr, Dim());
        else
            DrawText(g, queryEditor.text, input, tr, TextColor(), StringAlignmentNear, false);

        if (caretOn)
        {
            std::wstring prefix = queryEditor.text.substr(0, (size_t)queryEditor.caret);
            float cx = textX + MeasureTextWidth(prefix, input) + 1 * s;
            Pen caret(Accent(), 1.5f * s);
            g.DrawLine(&caret, PointF(cx, sr.Y + 9 * s), PointF(cx, sr.GetBottom() - 9 * s));
        }

        RectF lr((REAL)listRect.left, (REAL)listRect.top,
                 (REAL)(listRect.right - listRect.left),
                 (REAL)(listRect.bottom - listRect.top));
        FillRounded(g, lr, 12 * s, Color(10, 255, 255, 255));
        StrokeRounded(g, lr, 12 * s, Color(26, 255, 255, 255), 1.0f);

        float rowH = 40 * s;
        std::vector<std::wstring> visibleIds;
        for (int r = 0; r < rowsVisible; ++r)
        {
            int idx = scroll + r;
            if (idx >= (int)filtered.size()) break;
            const StoreAppEntry& a = apps[filtered[idx]];
            visibleIds.push_back(a.aumid);

            float ry = (float)listRect.top + 4 * s + r * rowH;
            RectF row(lr.X + 4 * s, ry, lr.Width - 8 * s, rowH - 4 * s);

            if (idx == selected)
                FillRounded(g, row, 8 * s, Color(40, 142, 160, 255));

            auto icon = PickerIcon(a.aumid);
            if (icon)
                g.DrawImage(icon.get(), RectF(row.X + 6 * s, row.Y + 5 * s, 26 * s, 26 * s),
                            0, 0, (REAL)icon->GetWidth(), (REAL)icon->GetHeight(), UnitPixel);
            else
            {
                Font initial(&family, 14 * s, FontStyleBold, UnitPixel);
                DrawText(g, a.name.empty() ? L"?" : a.name.substr(0, 1), initial,
                         RectF(row.X + 6 * s, row.Y + 4 * s, 26 * s, 26 * s), TextColor(),
                         StringAlignmentCenter);
            }

            DrawText(g, a.name, rowFont, RectF(row.X + 42 * s, row.Y, row.Width - 48 * s, row.Height),
                     TextColor());
        }

        for (auto it = pickerIcons.begin(); it != pickerIcons.end();)
        {
            if (std::find(visibleIds.begin(), visibleIds.end(), it->first) ==
                visibleIds.end())
                it = pickerIcons.erase(it);
            else
                ++it;
        }

        if (filtered.empty())
            DrawText(g, L"Ничего не найдено", rowFont, RectF(lr.X, lr.Y, lr.Width, lr.Height),
                     Dim(), StringAlignmentCenter);

        if ((int)filtered.size() > rowsVisible)
        {
            float trackH = lr.Height - 16 * s;
            float thumbH = std::max(20 * s, trackH * rowsVisible / (float)filtered.size());
            float maxScroll = (float)((int)filtered.size() - rowsVisible);
            float t = (maxScroll > 0) ? scroll / maxScroll : 0;
            float ty = lr.Y + 8 * s + t * (trackH - thumbH);
            FillRounded(g, RectF(lr.GetRight() - 8 * s, ty, 3 * s, thumbH), 1.5f * s,
                        Color(70, 255, 255, 255));
        }

        DrawText(g, L"Найдено: " + std::to_wstring(filtered.size()), small,
                 RectF(contentX, footerY, contentW - 200 * s, 38 * s), Dim());

        DrawGhostButton(g, RectF((REAL)cancelRect.left, (REAL)cancelRect.top,
                                 (REAL)(cancelRect.right - cancelRect.left),
                                 (REAL)(cancelRect.bottom - cancelRect.top)),
                        L"Отмена", btn, hover == 100);
    }

    void AddSelected()
    {
        if (filtered.empty()) return;
        int idx = selected;
        if (idx < 0 || idx >= (int)filtered.size()) return;
        chosen = apps[filtered[idx]];
        ok = true;
        Close();
    }

    void OnMove(int x, int y) override
    {
        int h = -1;
        if (x >= cancelRect.left && x < cancelRect.right && y >= cancelRect.top &&
            y < cancelRect.bottom)
            h = 100;

        if (x >= listRect.left && x < listRect.right && y >= listRect.top &&
            y < listRect.bottom)
        {
            int r = (int)((y - listRect.top - 4 * app.scale) / (40 * app.scale));
            if (r >= 0 && r < rowsVisible)
            {
                int idx = scroll + r;
                if (idx >= 0 && idx < (int)filtered.size() && selected != idx)
                {
                    selected = idx;
                    Paint();
                }
            }
        }

        if (h != hover)
        {
            hover = h;
            Paint();
        }
    }

    void OnClick(int x, int y) override
    {
        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            Close();
            return;
        }
        if (x >= cancelRect.left && x < cancelRect.right && y >= cancelRect.top &&
            y < cancelRect.bottom)
        {
            Close();
            return;
        }
        if (x >= listRect.left && x < listRect.right && y >= listRect.top &&
            y < listRect.bottom)
        {
            int r = (int)((y - listRect.top - 4 * app.scale) / (40 * app.scale));
            if (r >= 0 && r < rowsVisible)
            {
                int idx = scroll + r;
                if (idx >= 0 && idx < (int)filtered.size())
                {
                    selected = idx;
                    AddSelected();
                }
            }
        }
    }

    void OnKey(WPARAM vk) override
    {
        if (vk == VK_RETURN) { AddSelected(); return; }
        if (vk == VK_DOWN)
        {
            if (selected + 1 < (int)filtered.size()) selected++;
            EnsureVisible();
            Paint();
            return;
        }
        if (vk == VK_UP)
        {
            if (selected > 0) selected--;
            EnsureVisible();
            Paint();
            return;
        }

        if (vk == VK_BACK) queryEditor.Backspace();
        else if (vk == VK_DELETE) queryEditor.DeleteForward();
        else if (vk == VK_LEFT) queryEditor.Left();
        else if (vk == VK_RIGHT) queryEditor.Right();
        else if (vk == VK_HOME) { queryEditor.caret = 0; queryEditor.selectAll = false; }
        else if (vk == VK_END)
        {
            queryEditor.caret = (int)queryEditor.text.size();
            queryEditor.selectAll = false;
        }

        caretOn = true;
        selected = 0;
        scroll = 0;
        Refilter();
        Paint();
    }

    void OnChar(wchar_t ch) override
    {
        if (ch >= 32 && ch != 127)
        {
            queryEditor.Insert(ch);
            caretOn = true;
            selected = 0;
            scroll = 0;
            Refilter();
            Paint();
        }
    }

    void OnWheel(int delta) override
    {
        int maxScroll = std::max(0, (int)filtered.size() - rowsVisible);
        if (delta < 0) scroll += 3;
        else scroll -= 3;
        if (scroll < 0) scroll = 0;
        if (scroll > maxScroll) scroll = maxScroll;
        Paint();
    }
};

static void OpenAppPicker()
{
    AppPickerOverlay dlg;
    dlg.apps = LoadStoreApps();
    dlg.blink = true;
    dlg.Build();
    dlg.Refilter();

    RECT orc{};
    GetWindowRect(app.hwnd, &orc);
    int x = orc.left + ((orc.right - orc.left) - dlg.width) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - dlg.height) / 2;
    ClampToWorkArea(x, y, dlg.width, dlg.height);
    if (y < 0) y = 0;

    if (!dlg.Create(dlg.width, dlg.height, x, y))
        return;

    dlg.ShowModal();
    if (dlg.ok)
        AddStoreApp(dlg.chosen);

    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

struct StartMenuOverlay : Overlay
{
    int apps = 0, unknown = 0;
    bool failed = false;
    bool empty = false;
    bool replace = false;
    bool ok = false;

    RECT addRect{}, replaceRect{}, cancelRect{};
    float contentX = 0, contentW = 0;
    float titleY = 0, subtitleY = 0, statsY = 0, optionsY = 0, noteY = 0, footerY = 0;
    int noteLines = 0;

    void Build()
    {
        float s = app.scale;
        int W = (int)std::lround(540 * s);
        contentX = 46 * s;
        contentW = W - contentX * 2;

        FontFamily family(L"Segoe UI Variable Text");
        Font small(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        std::wstring note = L"Перед импортом сохраним копию конфига в config.backup.json.";
        noteLines = (int)WrapText(note, small, contentW).size();

        float outer = 22 * s, innerTop = 20 * s, innerBottom = 22 * s;
        titleY = outer + innerTop;
        subtitleY = titleY + 26 * s + 2 * s;
        statsY = subtitleY + 18 * s + 16 * s;
        optionsY = statsY + (1 + (unknown > 0 ? 1 : 0)) * 17 * s + 18 * s;

        float optionsBottom = 0;
        if (failed || empty)
        {
            addRect = RECT{};
            replaceRect = RECT{};
            optionsBottom = statsY + 22 * s;
        }
        else
        {
            addRect = { (LONG)contentX, (LONG)optionsY, (LONG)(contentX + contentW),
                        (LONG)(optionsY + 58 * s) };
            replaceRect = { (LONG)contentX, (LONG)(optionsY + 68 * s), (LONG)(contentX + contentW),
                            (LONG)(optionsY + 126 * s) };
            optionsBottom = (float)replaceRect.bottom;
        }
        noteY = optionsBottom + 12 * s;
        footerY = noteY + noteLines * 16 * s + 14 * s;

        Font btn(&family, 13 * s, FontStyleBold, UnitPixel);
        float cw = std::max(84 * s, MeasureTextWidth(L"Отмена", btn) + 32 * s);
        cancelRect = { (LONG)(contentX + contentW - cw), (LONG)footerY,
                       (LONG)(contentX + contentW), (LONG)(footerY + 38 * s) };

        width = W;
        height = (int)std::lround(footerY + 38 * s + innerBottom + outer);
    }

    void DrawOption(Graphics& g, RECT r, const wchar_t* title, const wchar_t* desc, bool hot)
    {
        float s = app.scale;
        RectF box((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
        FillRounded(g, box, 12 * s, Color(14, 255, 255, 255));
        StrokeRounded(g, box, 12 * s, hot ? Accent() : Color(31, 255, 255, 255), 1.0f);

        FontFamily family(L"Segoe UI Variable Text");
        Font bold(&family, 14 * s, FontStyleBold, UnitPixel);
        Font small(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        DrawText(g, title, bold, RectF(box.X + 14 * s, box.Y + 9 * s, box.Width - 28 * s, 20 * s),
                 TextColor());
        DrawText(g, desc, small, RectF(box.X + 14 * s, box.Y + 31 * s, box.Width - 28 * s, 18 * s),
                 Muted());
    }

    void Draw(Graphics& g) override
    {
        float s = app.scale;
        PaintOverlayPanel(g, width, height, 18 * s, 22 * s);

        FontFamily family(L"Segoe UI Variable Text");
        FontFamily displayFamily(L"Segoe UI Variable Display");
        Font title(&displayFamily, 20 * s, FontStyleBold, UnitPixel);
        Font subtitle(&family, 12.5f * s, FontStyleRegular, UnitPixel);
        Font small(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        Font btn(&family, 13 * s, FontStyleBold, UnitPixel);

        DrawText(g, L"Импорт из меню «Пуск»", title, RectF(contentX, titleY, contentW, 26 * s),
                 TextColor());
        DrawText(g, L"Закреплённые приложения", subtitle,
                 RectF(contentX, subtitleY, contentW, 18 * s), Muted());

        if (failed)
        {
            DrawText(g, L"Не удалось прочитать «Закреплено». Нужен Windows 11.", small,
                     RectF(contentX, statsY, contentW, 17 * s), Color(255, 255, 122, 138));
        }
        else if (empty)
        {
            DrawText(g, L"В «Закреплено» нет приложений.", small,
                     RectF(contentX, statsY, contentW, 17 * s), Dim());
        }
        else
        {
            DrawText(g, L"Закреплено приложений: " + std::to_wstring(apps), small,
                     RectF(contentX, statsY, contentW, 17 * s), Dim());
            if (unknown > 0)
                DrawText(g, L"Не удалось распознать: " + std::to_wstring(unknown), small,
                         RectF(contentX, statsY + 17 * s, contentW, 17 * s), Dim());

            DrawOption(g, addRect, L"Дополнить", L"Оставить текущее и добавить закреплённое",
                       hover == 100);
            DrawOption(g, replaceRect, L"Заменить",
                       L"Корень станет как «Закреплено», док сохранится", hover == 101);
        }

        std::wstring note = L"Перед импортом сохраним копию конфига в config.backup.json.";
        Font hintFont(&family, 11.5f * s, FontStyleRegular, UnitPixel);
        auto wrapped = WrapText(note, hintFont, contentW);
        for (size_t i = 0; i < wrapped.size(); ++i)
            DrawText(g, wrapped[i], hintFont, RectF(contentX, noteY + i * 16 * s, contentW, 16 * s),
                     Dim());

        DrawGhostButton(g, RectF((REAL)cancelRect.left, (REAL)cancelRect.top,
                                 (REAL)(cancelRect.right - cancelRect.left),
                                 (REAL)(cancelRect.bottom - cancelRect.top)),
                        L"Отмена", btn, hover == 102);
    }

    bool In(RECT r, int x, int y) const
    {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    void OnMove(int x, int y) override
    {
        int h = -1;
        if (!failed && !empty)
        {
            if (In(addRect, x, y)) h = 100;
            else if (In(replaceRect, x, y)) h = 101;
        }
        if (In(cancelRect, x, y)) h = 102;

        if (h != hover)
        {
            hover = h;
            Paint();
        }
    }

    void OnClick(int x, int y) override
    {
        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            Close();
            return;
        }
        if (In(cancelRect, x, y)) { Close(); return; }
        if (failed || empty) return;
        if (In(addRect, x, y)) { replace = false; ok = true; Close(); return; }
        if (In(replaceRect, x, y)) { replace = true; ok = true; Close(); return; }
    }
};

static void OpenStartMenuImport()
{
    PinnedStartApps pins = LoadPinnedStartApps();

    StartMenuOverlay dlg;
    dlg.apps = (int)pins.items.size();
    dlg.unknown = pins.unknown;
    dlg.failed = pins.failed;
    dlg.empty = pins.items.empty();
    dlg.Build();

    RECT orc{};
    GetWindowRect(app.hwnd, &orc);
    int x = orc.left + ((orc.right - orc.left) - dlg.width) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - dlg.height) / 2;
    ClampToWorkArea(x, y, dlg.width, dlg.height);
    if (y < 0) y = 0;

    if (!dlg.Create(dlg.width, dlg.height, x, y))
        return;

    dlg.ShowModal();
    if (dlg.ok)
        ImportStartMenu(std::move(pins.items), dlg.replace);
}

static void NewFolder()
{
    std::wstring name;
    if (!DarkPrompt(L"Новая папка", L"Название папки", L"Новая папка", true, L"OK", name))
        return;

    name = TrimStr(name);
    if (name.empty())
        name = L"Новая папка";

    Item it;
    it.type = L"folder";
    it.name = name;

    auto* list = app.currentFolder ? &app.currentFolder->items : &app.config.items;
    list->push_back(std::move(it));
    SaveConfig(app.config);
    RefreshState();
    SetStatus(L"Папка создана.");
}

static void RenameItem(Item* item)
{
    if (!item) return;

    std::wstring name;
    if (!DarkPrompt(L"Переименовать", L"Название", item->name, true, L"OK", name, false))
        return;

    name = TrimStr(name);
    if (name.empty())
        return;

    item->name = name;
    SaveConfig(app.config);
    RefreshState();
    SetStatus(L"Переименовано.");
}

static std::wstring ItemLocation(const Item& item)
{
    if (!item.path.empty() && (FileExists(item.path) || DirExists(item.path)))
        return item.path;

    if (item.type == L"command")
    {
        std::wstring resolved = ResolveCommand(item.command);
        if (!resolved.empty() && (FileExists(resolved) || DirExists(resolved)))
            return resolved;
    }
    return {};
}

static void ShowItemMenu(Item* item, POINT pt)
{
    if (!item)
        return;

    std::vector<MenuEntry> entries;

    if (item->IsFolder())
    {
        entries.push_back({ L"Открыть", false, false, false, [item] { OpenFolder(item); } });
        entries.push_back({ L"Переименовать", false, false, false, [item] { RenameItem(item); } });
    }
    else
    {
        entries.push_back({ L"Запустить", false, false, false, [item] { Launch(*item, false); } });
        if (item->CanElevate())
            entries.push_back({ L"Запустить от администратора", false, false, false,
                                [item] { Launch(*item, true); } });
        entries.push_back({ L"Переименовать", false, false, false, [item] { RenameItem(item); } });
    }

    std::wstring location = ItemLocation(*item);
    if (!location.empty())
    {
        entries.push_back({ L"", true });
        entries.push_back({ L"Показать в проводнике", false, false, false, [location] {
            std::wstring args = L"/select,\"" + location + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        } });
    }

    entries.push_back({ L"", true });
    entries.push_back({ item->pinned ? L"Открепить" : L"Закрепить", false, false, false,
                        [item] {
                            item->pinned = !item->pinned;
                            if (item->pinned)
                                item->pinOrder = NextPinOrder();
                            SaveConfig(app.config);
                            RefreshState();
                            SetStatus(item->pinned ? L"Закреплено." : L"Откреплено.");
                        } });

    std::vector<MenuEntry> moveChildren;
    if (app.currentFolder)
        moveChildren.push_back({ L"← В корень", false, false, false, [item] { MoveItem(item, nullptr); } });

    std::function<void(std::vector<Item>&, std::vector<MenuEntry>&)> addFolders =
        [&](std::vector<Item>& list, std::vector<MenuEntry>& out)
    {
        for (auto& f : list)
        {
            if (!f.IsFolder()) continue;
            if (&f == item) continue;
            if (item->IsFolder() && IsInside(item, &f)) continue;

            MenuEntry e;
            e.text = f.name;
            Item* fp = &f;
            if (app.currentFolder == fp)
                e.action = [] {};
            else
                e.action = [item, fp] { MoveItem(item, fp); };

            std::vector<MenuEntry> kids;
            addFolders(f.items, kids);

            if (!kids.empty())
            {
                // Можно выбрать саму папку, а не только её подпапки.
                if (app.currentFolder != fp)
                {
                    MenuEntry self;
                    self.text = L"Переместить в «" + f.name + L"»";
                    self.action = [item, fp] { MoveItem(item, fp); };
                    e.children.push_back(std::move(self));
                    e.children.push_back({ L"", true });
                }
                for (auto& k : kids)
                    e.children.push_back(std::move(k));
            }

            out.push_back(std::move(e));
        }
    };
    addFolders(app.config.items, moveChildren);

    if (!moveChildren.empty())
    {
        entries.push_back({ L"", true });
        MenuEntry mv;
        mv.text = L"Переместить в";
        mv.children = std::move(moveChildren);
        entries.push_back(std::move(mv));
    }

    entries.push_back({ L"", true });
    entries.push_back({ L"Выше", false, false, false, [item] { ReorderItem(item, -1); } });
    entries.push_back({ L"Ниже", false, false, false, [item] { ReorderItem(item, 1); } });
    entries.push_back({ L"", true });
    entries.push_back({ L"Удалить", false, false, true, [item] { DeleteItem(item); } });

    RunDarkMenu(std::move(entries), pt.x, pt.y);
}

static void AddFromFileDialog()
{
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.hwnd;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Программы и ярлыки\0*.exe;*.lnk;*.url;*.bat;*.cmd;*.ps1;*.py\0Все файлы\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER;
    app.suppressHide++;
    BOOL ok = GetOpenFileNameW(&ofn);
    app.suppressHide--;
    if (ok)
        AddPaths({ file });
}

static void AddFromFolderDialog()
{
    BROWSEINFOW bi{};
    bi.hwndOwner = app.hwnd;
    bi.lpszTitle = L"Выберите папку";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    app.suppressHide++;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    app.suppressHide--;
    if (!pidl) return;
    wchar_t path[MAX_PATH]{};
    if (SHGetPathFromIDListW(pidl, path))
        AddPaths({ path });
    CoTaskMemFree(pidl);
}

static void ShowAddMenu(POINT pt)
{
    std::vector<MenuEntry> entries;
    entries.push_back({ L"Добавить файл…", false, false, false, [] { AddFromFileDialog(); } });
    entries.push_back({ L"Добавить папку…", false, false, false, [] { AddFromFolderDialog(); } });
    entries.push_back({ L"Добавить приложение…", false, false, false, [] { OpenAppPicker(); } });
    entries.push_back({ L"", true });
    entries.push_back({ L"Новая папка…", false, false, false, [] { NewFolder(); } });
    RunDarkMenu(std::move(entries), pt.x, pt.y);
}

static void SuspendNow()
{
    HMODULE lib = GetModuleHandleW(L"powrprof.dll");
    if (!lib)
        lib = LoadLibraryW(L"powrprof.dll");
    if (!lib)
        return;

    using SetSuspendStateFn = BOOLEAN(WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
    auto fn = (SetSuspendStateFn)GetProcAddress(lib, "SetSuspendState");
    if (fn)
        fn(FALSE, FALSE, FALSE);
}

static void SwitchUserNow()
{
    if (WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, FALSE))
        return;

    wchar_t systemDir[MAX_PATH]{};
    GetSystemDirectoryW(systemDir, MAX_PATH);
    std::wstring exe = Join(systemDir, L"tsdiscon.exe");

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process{};
    if (CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &startup, &process))
    {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

static void ShowPowerMenu(POINT pt)
{
    std::vector<MenuEntry> entries;

    entries.push_back({ L"Параметры входа", false, false, false, [] {
        ShellExecuteW(nullptr, L"open", L"ms-settings:signinoptions", nullptr, nullptr, SW_SHOWNORMAL);
    } });
    entries.push_back({ L"", true });
    entries.push_back({ L"Переключить пользователя", false, false, false, [] { SwitchUserNow(); } });
    entries.push_back({ L"Выход", false, false, false, [] {
        ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/l", nullptr, SW_HIDE);
    } });
    entries.push_back({ L"Заблокировать", false, false, false, [] {
        ShellExecuteW(nullptr, L"open", L"rundll32.exe", L"user32.dll,LockWorkStation", nullptr, SW_HIDE);
    } });
    entries.push_back({ L"", true });
    entries.push_back({ L"Спящий режим", false, false, false, [] { SuspendNow(); } });
    entries.push_back({ L"", true });
    entries.push_back({ L"Завершение работы", false, false, false, [] {
        ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/s /t 0", nullptr, SW_HIDE);
    } });
    entries.push_back({ L"Перезапуск", false, false, false, [] {
        ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/r /t 0", nullptr, SW_HIDE);
    } });

    RunDarkMenu(std::move(entries), pt.x, pt.y);
}
// ---------------------------------------------------------------------------
// Трей / автозапуск / горячая клавиша
// ---------------------------------------------------------------------------
static void SetRunValue(bool enabled)
{
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    if (enabled)
    {
        std::wstring cmd = L"\"" + ExePath() + L"\"";
        RegSetValueExW(key, L"FolderLauncher", 0, REG_SZ, (const BYTE*)cmd.c_str(),
                       (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    }
    else
    {
        RegDeleteValueW(key, L"FolderLauncher");
    }
    RegCloseKey(key);
}

static bool IsProcessElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION info{};
    DWORD size = 0;
    bool elevated = GetTokenInformation(token, TokenElevation, &info, sizeof(info), &size) &&
                    info.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

static bool HasCommandArg(const wchar_t* arg)
{
    return wcsstr(GetCommandLineW(), arg) != nullptr;
}

static bool RelaunchWinKeyHelper(bool installTask)
{
    std::wstring args = installTask ? L"--winkey-helper --install-task" : L"--winkey-helper";
    HINSTANCE r = ShellExecuteW(nullptr, L"runas", ExePath().c_str(), args.c_str(),
                                nullptr, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

static int RunHidden(const std::wstring& cmdLine)
{
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring buffer = cmdLine;
    if (!CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return -1;

    WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

static std::wstring CurrentUserSamName()
{
    wchar_t name[256]{};
    ULONG size = 256;
    HMODULE secur32 = LoadLibraryW(L"secur32.dll");
    if (secur32)
    {
        typedef BOOLEAN(WINAPI *GetUserNameExFn)(int, LPWSTR, PULONG);
        auto fn = (GetUserNameExFn)GetProcAddress(secur32, "GetUserNameExW");
        bool ok = fn && fn(2 /* NameSamCompatible */, name, &size);
        FreeLibrary(secur32);
        if (ok)
            return name;
    }

    wchar_t user[256]{}, computer[256]{};
    DWORD u = 256, c = 256;
    GetUserNameW(user, &u);
    GetComputerNameW(computer, &c);
    return std::wstring(computer) + L"\\" + user;
}

static std::wstring XmlEscape(const std::wstring& text)
{
    std::wstring out;
    for (wchar_t c : text)
    {
        switch (c)
        {
        case L'&': out += L"&amp;"; break;
        case L'<': out += L"&lt;"; break;
        case L'>': out += L"&gt;"; break;
        case L'"': out += L"&quot;"; break;
        case L'\'': out += L"&apos;"; break;
        default: out += c;
        }
    }
    return out;
}

static const wchar_t* kWinKeyTaskName = L"FolderLauncher WinKey";

static bool CreateWinKeyHelperTask()
{
    if (!IsProcessElevated())
        return false;

    std::wstring user = XmlEscape(CurrentUserSamName());
    std::wstring exe = XmlEscape(ExePath());

    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        L"  <RegistrationInfo><Description>FolderLauncher: перехват Win в играх</Description></RegistrationInfo>\n"
        L"  <Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + user + L"</UserId></LogonTrigger></Triggers>\n"
        L"  <Principals><Principal id=\"Author\"><UserId>" + user + L"</UserId>"
        L"<LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\n"
        L"  <Settings>\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\n"
        L"    <AllowHardTerminate>true</AllowHardTerminate>\n"
        L"    <StartWhenAvailable>true</StartWhenAvailable>\n"
        L"    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\n"
        L"    <IdleSettings><StopOnIdleEnd>false</StopOnIdleEnd><RestartOnIdle>false</RestartOnIdle></IdleSettings>\n"
        L"    <AllowStartOnDemand>true</AllowStartOnDemand>\n"
        L"    <Enabled>true</Enabled>\n"
        L"    <Hidden>false</Hidden>\n"
        L"    <RunOnlyIfIdle>false</RunOnlyIfIdle>\n"
        L"    <WakeToRun>false</WakeToRun>\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\n"
        L"    <Priority>7</Priority>\n"
        L"  </Settings>\n"
        L"  <Actions Context=\"Author\"><Exec><Command>" + exe +
        L"</Command><Arguments>--winkey-helper</Arguments></Exec></Actions>\n"
        L"</Task>\n";

    std::wstring path = Join(TempDirectory(), L"FolderLauncher-winkey-task.xml");
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (!file)
        return false;
    const wchar_t bom = 0xFEFF;
    fwrite(&bom, sizeof(bom), 1, file);
    fwrite(xml.data(), sizeof(wchar_t), xml.size(), file);
    fclose(file);

    int code = RunHidden(L"schtasks.exe /Create /TN \"" + std::wstring(kWinKeyTaskName) +
                         L"\" /XML \"" + path + L"\" /F");
    DeleteFileW(path.c_str());

    // Задача старого формата больше не нужна.
    RunHidden(L"schtasks.exe /Delete /TN \"FolderLauncher\" /F");
    return code == 0;
}

static bool RunWinKeyHelperTask()
{
    return RunHidden(L"schtasks.exe /Run /TN \"" + std::wstring(kWinKeyTaskName) + L"\"") == 0;
}

static void SyncAutostart()
{
    SetRunValue(app.config.startWithWindows);
}

static void SetAutoStart(bool enabled)
{
    app.config.startWithWindows = enabled;
    SyncAutostart();
    SaveConfig(app.config);
}

static void MigrateAutostart()
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;

    RegDeleteValueW(key, L"FolderLauncher2");
    RegCloseKey(key);

    SyncAutostart();
    SaveConfig(app.config);
}

static void InitTray()
{
    app.trayIcon = LoadIconW(app.instance, MAKEINTRESOURCEW(IDI_APP));
    if (!app.trayIcon) app.trayIcon = LoadIconW(nullptr, IDI_APPLICATION);
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = app.hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = app.trayIcon;
    wcscpy_s(nid.szTip, L"FolderLauncher");
    Shell_NotifyIconW(NIM_ADD, &nid);
}

static void RemoveTray()
{
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = app.hwnd;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void ShowTrayMenu(POINT pt)
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"Открыть");
    AppendMenuW(menu, MF_STRING, 2, L"Настройки");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (app.config.startWithWindows ? MF_CHECKED : 0), 3, L"Запускать с Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 4, L"Выход");

    SetForegroundWindow(app.hwnd);
    app.suppressHide++;
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, app.hwnd, nullptr);
    app.suppressHide--;
    DestroyMenu(menu);

    if (cmd == 1) ShowWindow(app.hwnd, SW_SHOW), SetForegroundWindow(app.hwnd), Render();
    else if (cmd == 2) OpenSettings();
    else if (cmd == 3) SetAutoStart(!app.config.startWithWindows);
    else if (cmd == 4) PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
}

static UINT ParseKey(const std::wstring& token)
{
    if (token.size() == 1)
    {
        wchar_t c = token[0];
        if (c >= L'a' && c <= L'z') c -= 32;
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return (UINT)c;
    }
    if (token == L"Space") return VK_SPACE;
    if (token == L"Tab") return VK_TAB;
    if (token == L"`" || token == L"OemTilde") return VK_OEM_3;
    if (token.size() >= 2 && token[0] == L'F')
    {
        int n = _wtoi(token.c_str() + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    return 0;
}

static bool ParseHotkey(const std::wstring& text, UINT& mods, UINT& vk)
{
    mods = MOD_NOREPEAT;
    vk = 0;
    std::wstring last;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t p = text.find(L'+', start);
        std::wstring part = text.substr(start, p == std::wstring::npos ? std::wstring::npos : p - start);
        if (!part.empty())
        {
            std::wstring low = Lower(part);
            if (low == L"ctrl" || low == L"control") mods |= MOD_CONTROL;
            else if (low == L"alt") mods |= MOD_ALT;
            else if (low == L"shift") mods |= MOD_SHIFT;
            else if (low == L"win" || low == L"windows") mods |= MOD_WIN;
            else last = part;
        }
        if (p == std::wstring::npos) break;
        start = p + 1;
    }
    vk = ParseKey(last);
    return vk != 0 && mods != MOD_NOREPEAT;
}

static bool TryRegisterHotkey(const std::wstring& text)
{
    UINT mods = 0, vk = 0;
    if (!ParseHotkey(text, mods, vk)) return false;
    if (!RegisterHotKey(app.hwnd, HOTKEY_ID, mods, vk)) return false;
    app.activeHotkey = text;
    return true;
}

static void InitHotkey()
{
    if (TryRegisterHotkey(app.config.hotkey)) return;
    const wchar_t* fallback[] = { L"Alt+Space", L"Ctrl+Alt+Space", L"Ctrl+Shift+Space", L"Ctrl+Alt+L" };
    for (auto* f : fallback)
    {
        if (TryRegisterHotkey(f)) return;
    }
}

// ---------------------------------------------------------------------------
// Перехват клавиши Win
// ---------------------------------------------------------------------------
static HHOOK g_winHook = nullptr;
static HANDLE g_winHookThread = nullptr;
static DWORD g_winHookThreadId = 0;
static bool g_winHookActive = false;

static bool g_winDown = false;
static bool g_winCombo = false;
static DWORD g_winKeyVk = VK_LWIN;

static bool g_helperMode = false;
static HANDLE g_winKeyWanted = nullptr;
static const wchar_t* kWinKeyEventName = L"Local\\FolderLauncher.WinKeyEnabled";
static const wchar_t* kWinKeyHelperMutex = L"Local\\FolderLauncher.WinKeyHelper";

static void ForwardWinKey()
{
    HWND target = app.hwnd;
    if (!target)
        target = FindWindowW(kClassName, nullptr);
    if (target)
        PostMessageW(target, WM_APP_WINKEY, 0, 0);
}

static LRESULT CALLBACK WinKeyProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION)
    {
        const KBDLLHOOKSTRUCT* kb = (const KBDLLHOOKSTRUCT*)lParam;
        bool injected = (kb->flags & LLKHF_INJECTED) != 0;
        bool up = wParam == WM_KEYUP || wParam == WM_SYSKEYUP;
        bool isWin = kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN;

        if (!injected)
        {
            if (isWin)
            {
                if (!up)
                {
                    if (!g_winDown)
                    {
                        g_winDown = true;
                        g_winCombo = false;
                        g_winKeyVk = kb->vkCode;
                    }
                    return 1;
                }

                if (!g_winDown)
                    return 1;

                bool combo = g_winCombo;
                g_winDown = false;
                g_winCombo = false;

                if (combo)
                    return CallNextHookEx(g_winHook, code, wParam, lParam);

                ForwardWinKey();
                return 1;
            }

            // Нажали другую клавишу при зажатом Win — возвращаем Win системе,
            // чтобы работали сочетания (Win+E, Win+R и т.д.).
            if (g_winDown && !g_winCombo)
            {
                g_winCombo = true;
                INPUT input{};
                input.type = INPUT_KEYBOARD;
                input.ki.wVk = (WORD)g_winKeyVk;
                SendInput(1, &input, sizeof(INPUT));
            }
        }
    }
    return CallNextHookEx(g_winHook, code, wParam, lParam);
}

static DWORD WINAPI WinKeyThread(LPVOID)
{
    g_winHook = SetWindowsHookExW(WH_KEYBOARD_LL, WinKeyProc, GetModuleHandleW(nullptr), 0);
    if (!g_winHook)
        return 0;

    HANDLE wanted = nullptr;
    if (g_helperMode)
    {
        for (int i = 0; i < 150 && !wanted; ++i)
        {
            wanted = OpenEventW(SYNCHRONIZE, FALSE, kWinKeyEventName);
            if (!wanted)
                Sleep(100);
        }
        if (!wanted)
        {
            UnhookWindowsHookEx(g_winHook);
            g_winHook = nullptr;
            return 0;
        }
        SetTimer(nullptr, 0, 1000, nullptr);
    }

    bool everSeen = false;
    int missing = 0;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (g_helperMode && msg.message == WM_TIMER)
        {
            bool enabled = WaitForSingleObject(wanted, 0) == WAIT_OBJECT_0;
            bool hasMain = FindWindowW(kClassName, nullptr) != nullptr;
            if (hasMain)
                everSeen = true;

            if (!enabled || (everSeen && !hasMain))
            {
                if (++missing >= 2)
                {
                    PostQuitMessage(0);
                    continue;
                }
            }
            else
            {
                missing = 0;
            }
            continue;
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (wanted)
        CloseHandle(wanted);
    UnhookWindowsHookEx(g_winHook);
    g_winHook = nullptr;
    return 0;
}

static void SetWinKeyHook(bool enabled)
{
    if (enabled && !g_winHookActive)
    {
        g_winHookActive = true;
        g_winHookThread = CreateThread(nullptr, 0, WinKeyThread, nullptr, 0, &g_winHookThreadId);
        if (!g_winHookThread)
            g_winHookActive = false;
    }
    else if (!enabled && g_winHookActive)
    {
        g_winHookActive = false;
        if (g_winHookThreadId)
            PostThreadMessageW(g_winHookThreadId, WM_QUIT, 0, 0);
        if (g_winHookThread)
        {
            WaitForSingleObject(g_winHookThread, 2000);
            CloseHandle(g_winHookThread);
            g_winHookThread = nullptr;
        }
        g_winDown = false;
        g_winCombo = false;
    }
}

static int RunWinKeyHelper()
{
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kWinKeyHelperMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(mutex);
        return 0;
    }

    if (HasCommandArg(L"--install-task"))
        CreateWinKeyHelperTask();

    g_helperMode = true;
    SetWinKeyHook(true);
    if (g_winHookThread)
        WaitForSingleObject(g_winHookThread, INFINITE);

    if (mutex)
        CloseHandle(mutex);
    return 0;
}

static void SetWinKeyWanted(bool wanted)
{
    if (wanted)
    {
        if (!g_winKeyWanted)
            g_winKeyWanted = CreateEventW(nullptr, TRUE, TRUE, kWinKeyEventName);
        else
            SetEvent(g_winKeyWanted);
    }
    else if (g_winKeyWanted)
    {
        ResetEvent(g_winKeyWanted);
    }
}

static bool WinKeyHelperRunning()
{
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kWinKeyHelperMutex);
    bool running = mutex && GetLastError() == ERROR_ALREADY_EXISTS;
    if (mutex)
        CloseHandle(mutex);
    return running;
}

// Хук в самом лаунчере видит клавиши, пока в фокусе окна того же уровня прав.
// Для игр от администратора держим отдельный процесс-помощник с правами
// администратора: он ловит Win и пересылает нажатие в обычный лаунчер.
static void EnsureWinKeyHelper()
{
    bool useHelper = app.config.winKey && app.config.runAsAdmin;
    SetWinKeyWanted(useHelper);

    if (!useHelper)
    {
        SetWinKeyHook(app.config.winKey);
        return;
    }

    SetWinKeyHook(false);
    if (WinKeyHelperRunning())
        return;

    if (RunWinKeyHelperTask())
        return;

    RelaunchWinKeyHelper(true);
}

// ---------------------------------------------------------------------------
// Окно
// ---------------------------------------------------------------------------
static void ShowLauncher()
{
    app.query.clear();
    app.searchMode = false;
    app.searchFocus = true;
    app.scrollRow = 0;
    app.caretOn = true;
    app.currentFolder = nullptr;
    app.folderStack.clear();
    ClearSelection();
    SetVisibleItems();
    ApplyLayout((int)app.visible.size(), false);
    ShowWindow(app.hwnd, SW_SHOW);
    ForceForegroundWindow(app.hwnd);
    Render();
}

static void HideLauncher()
{
    if (app.positioning)
    {
        app.positioning = false;
        CenterOnCursorMonitor();
    }

    if (app.pressIndex >= 0)
        ReleaseCapture();
    if (app.hwnd) KillTimer(app.hwnd, TIMER_DRAG);
    app.pressIndex = -1;
    app.dragging = false;
    app.dragIndex = -1;
    app.dropSlot = -1;
    app.dropIntoFolder = false;
    app.dropFolderIndex = -1;
    app.tileShifts.clear();
    app.pressDockIndex = -1;
    app.dockDragging = false;
    app.dockDragIndex = -1;
    app.dropSlot = -1;
    app.dockDropSlot = -1;
    app.dockShifts.clear();
    ShowWindow(app.hwnd, SW_HIDE);
    ClearSelection();
    app.query.clear();
}

static void ConfirmCustomPosition()
{
    RECT wr{};
    GetWindowRect(app.hwnd, &wr);

    POINT center{ (wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2 };
    HMONITOR mon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    int spanX = std::max(1, (int)(mi.rcWork.right - mi.rcWork.left) - app.width);
    int spanY = std::max(1, (int)(mi.rcWork.bottom - mi.rcWork.top) - app.height);

    app.config.customX = std::clamp((double)(wr.left - mi.rcWork.left) / spanX, 0.0, 1.0);
    app.config.customY = std::clamp((double)(wr.top - mi.rcWork.top) / spanY, 0.0, 1.0);
    app.config.position = L"custom";
    app.positioning = false;
    SaveConfig(app.config);
    Render();
}

static void CancelCustomPosition()
{
    app.positioning = false;
    CenterOnCursorMonitor();
    Render();
}

static void AddPathFromDrop(const std::wstring& path, POINT client)
{
    Item* target = app.currentFolder;
    for (size_t i = 0; i < app.tileRects.size() && i < app.visible.size(); ++i)
    {
        RECT& r = app.tileRects[i];
        if (client.x >= r.left && client.x < r.right && client.y >= r.top && client.y < r.bottom)
        {
            if (app.visible[i]->IsFolder()) target = app.visible[i];
            break;
        }
    }
    auto* list = target ? &target->items : &app.config.items;
    list->push_back(MakeItemFromPath(path));
    SaveConfig(app.config);
    if (target) PrepareDeep(*target);
    RefreshState();
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, TIMER_UI, 500, nullptr);
        return 0;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Render();
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && app.suppressHide == 0)
            HideLauncher();
        return 0;

    case WM_HOTKEY:
        if (wParam == HOTKEY_ID)
        {
            if (g_overlayOpen) return 0;
            if (IsWindowVisible(hwnd)) HideLauncher();
            else ShowLauncher();
        }
        return 0;

    case WM_APP_SHOW:
        ShowLauncher();
        return 0;

    case WM_APP_WINKEY:
        if (g_overlayOpen) return 0;
        if (IsWindowVisible(hwnd)) HideLauncher();
        else ShowLauncher();
        return 0;

    case WM_APP_TRAY:
        if (LOWORD(lParam) == WM_LBUTTONUP || LOWORD(lParam) == WM_LBUTTONDBLCLK)
        {
            if (IsWindowVisible(hwnd)) HideLauncher();
            else ShowLauncher();
        }
        else if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU)
        {
            POINT pt;
            GetCursorPos(&pt);
            ShowTrayMenu(pt);
        }
        return 0;

    case WM_LBUTTONDOWN:
    {
        if (g_overlayOpen) return 0;
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);

        for (size_t i = 0; i < app.dockRects.size() && i < app.dockItems.size(); ++i)
        {
            RECT& r = app.dockRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            {
                app.pressDockIndex = (int)i;
                app.pressPos = POINT{ x, y };
                app.dockDragging = false;
                app.dockDragIndex = -1;
                app.dockDropSlot = -1;
                app.dockShifts.assign(app.dockItems.size(), AppState::TileShift{});
                SetCapture(hwnd);
                return 0;
            }
        }

        if (app.searchMode) return 0;


        for (size_t i = 0; i < app.tileRects.size() && i < app.visible.size(); ++i)
        {
            RECT& r = app.tileRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            {

                app.pressIndex = (int)i;
                app.pressPos = POINT{ x, y };
                app.dragging = false;
                app.dragIndex = -1;
                app.dropSlot = -1;
                app.dropIntoFolder = false;
                app.dropFolderIndex = -1;
                app.tileShifts.assign(app.visible.size(), AppState::TileShift{});
                SetCapture(hwnd);
                break;
            }
        }
        return 0;
    }

    case WM_MOUSEMOVE:
    {
        if (g_overlayOpen) return 0;
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);

        if (app.pressDockIndex >= 0)
        {
            if (!app.dockDragging &&
                (std::abs(x - app.pressPos.x) > 4 || std::abs(y - app.pressPos.y) > 4))
            {
                app.dockDragging = true;
                app.dockDragIndex = app.pressDockIndex;
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            }

            if (app.dockDragging)
            {
                app.dragPos = POINT{ x, y };
                app.hoverDock = -1;

                int n = (int)app.dockItems.size();
                int hoverDockIndex = -1;
                for (int i = 0; i < n && i < (int)app.dockRects.size(); ++i)
                {
                    if (i == app.dockDragIndex) continue;
                    RECT& r = app.dockRects[i];
                    if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
                    {
                        hoverDockIndex = i;
                        break;
                    }
                }

                int p = app.dockDragIndex;
                if (hoverDockIndex >= 0)
                {
                    RECT tr = app.dockRects[hoverDockIndex];
                    bool before = x < tr.left + (tr.right - tr.left) / 2;
                    int raw = before ? hoverDockIndex : hoverDockIndex + 1;
                    p = (raw > app.dockDragIndex) ? raw - 1 : raw;
                }
                if (p < 0) p = 0;
                if (p > n - 1) p = n - 1;
                app.dockDropSlot = p;

                float step = 50 * app.scale;
                for (int i = 0; i < n; ++i)
                {
                    auto& sh = app.dockShifts[i];
                    if (i == app.dockDragIndex)
                    {
                        sh.tx = 0;
                        sh.ty = 0;
                        continue;
                    }
                    int destPos = (i < app.dockDragIndex) ? i : i - 1;
                    int target = (destPos < p) ? destPos : destPos + 1;
                    sh.tx = (target - i) * step;
                    sh.ty = 0;
                }

                if (app.hwnd)
                    SetTimer(app.hwnd, TIMER_DRAG, 15, nullptr);

                Render();
                return 0;
            }
        }

        if (app.pressIndex >= 0)
        {
            if (!app.dragging &&
                (std::abs(x - app.pressPos.x) > 4 || std::abs(y - app.pressPos.y) > 4))
            {
                app.dragging = true;
                app.dragIndex = app.pressIndex;

                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            }

            if (app.dragging)
            {
                app.dragPos = POINT{ x, y };

                int hoverTile = -1;
                for (size_t i = 0; i < app.tileRects.size() && i < app.visible.size(); ++i)
                {
                    if ((int)i == app.dragIndex) continue;
                    RECT& r = app.tileRects[i];
                    if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
                    {
                        hoverTile = (int)i;
                        break;
                    }
                }

                bool intoFolder = false;
                int folderIndex = -1;
                if (hoverTile >= 0 && app.visible[hoverTile]->IsFolder())
                {
                    RECT tr = app.tileRects[hoverTile];
                    float s = app.scale;
                    float size = IconSizeDip() * s;
                    float ix = tr.left + ((tr.right - tr.left) - size) / 2;
                    float iy = tr.top + 10 * s;
                    if (x >= ix && x < ix + size && y >= iy && y < iy + size)
                    {
                        intoFolder = true;
                        folderIndex = hoverTile;
                    }
                }

                app.dropIntoFolder = intoFolder;
                app.dropFolderIndex = folderIndex;

                int n = (int)app.visible.size();
                if (intoFolder)
                {
                    app.dropSlot = -1;
                    for (auto& sh : app.tileShifts) { sh.tx = 0; sh.ty = 0; }
                }
                else
                {
                    int p;
                    if (hoverTile >= 0)
                    {
                        RECT tr = app.tileRects[hoverTile];
                        bool before = x < tr.left + (tr.right - tr.left) / 2;
                        int raw = before ? hoverTile : hoverTile + 1;
                        p = (raw > app.dragIndex) ? raw - 1 : raw;
                    }
                    else
                    {
                        p = n - 1;
                    }
                    if (p < 0) p = 0;
                    if (p > n - 1) p = n - 1;
                    app.dropSlot = p;

                    for (int i = 0; i < n; ++i)
                    {
                        auto& sh = app.tileShifts[i];
                        if (i == app.dragIndex)
                        {
                            sh.tx = 0;
                            sh.ty = 0;
                            continue;
                        }
                        int destPos = (i < app.dragIndex) ? i : i - 1;
                        int target = (destPos < p) ? destPos : destPos + 1;
                        int c0 = i % app.gridCols;
                        int r0 = i / app.gridCols;
                        int c1 = target % app.gridCols;
                        int r1 = target / app.gridCols;
                        sh.tx = (c1 - c0) * app.gridW;
                        sh.ty = (r1 - r0) * app.gridH;
                    }
                }

                if (app.hwnd)
                    SetTimer(app.hwnd, TIMER_DRAG, 15, nullptr);

                Render();
                return 0;
            }
        }

        int hover = -1;
        for (size_t i = 0; i < app.tileRects.size(); ++i)
        {
            RECT& r = app.tileRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            {
                hover = (int)i;
                break;
            }
        }

        int hoverDock = -1;
        if (hover < 0)
        {
            for (size_t i = 0; i < app.dockRects.size(); ++i)
            {
                RECT& r = app.dockRects[i];
                if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
                {
                    hoverDock = (int)i;
                    break;
                }
            }
        }

        POINT cur{ x, y };
        int hb = -1;
        if (PtInRect(&app.addRect, cur)) hb = 0;
        else if (PtInRect(&app.settingsRect, cur)) hb = 1;
        else if (PtInRect(&app.closeRect, cur)) hb = 2;
        else if (PtInRect(&app.powerRect, cur)) hb = 4;
        else if (app.currentFolder && PtInRect(&app.backRect, cur)) hb = 3;

        if (hover != app.hover || hb != app.hoverButton || hoverDock != app.hoverDock)
        {
            app.hover = hover;
            app.hoverButton = hb;
            app.hoverDock = hoverDock;
            Render();
        }
        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        if (g_overlayOpen) return 0;
        int count = (int)app.visible.size();
        int columns = app.layout.columns;
        if (app.searchMode && !HasCustomGrid())
            columns = std::max(1, (int)((app.width - 96 * app.scale) / (TileWidthDip() * app.scale)));
        int rows = columns > 0 ? (count + columns - 1) / columns : 0;
        if (rows > app.visibleRows)
        {
            int step = GET_WHEEL_DELTA_WPARAM(wParam) < 0 ? 3 : -3;
            app.scrollRow += step;
            int maxFirstRow = std::max(0, rows - app.visibleRows);
            if (app.scrollRow > maxFirstRow) app.scrollRow = maxFirstRow;
            if (app.scrollRow < 0) app.scrollRow = 0;
            app.hover = -1;
            Render();
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        if (g_overlayOpen) return 0;
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        auto in = [&](RECT r) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };


        if (app.pressDockIndex >= 0)
        {
            int press = app.pressDockIndex;
            bool wasDrag = app.dockDragging;
            int slot = app.dockDropSlot;

            ReleaseCapture();
            if (hwnd) KillTimer(hwnd, TIMER_DRAG);
            app.pressDockIndex = -1;
            app.dockDragging = false;
            app.dockDragIndex = -1;
            app.dockDropSlot = -1;
            app.dockShifts.clear();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));

            if (wasDrag)
            {
                if (slot >= 0 && press >= 0)
                {
                    auto pins = PinnedItems();
                    if (press < (int)pins.size())
                    {
                        Item* moved = pins[press];
                        pins.erase(pins.begin() + press);
                        int at = slot;
                        if (at < 0) at = 0;
                        if (at > (int)pins.size()) at = (int)pins.size();
                        pins.insert(pins.begin() + at, moved);
                        for (int i = 0; i < (int)pins.size(); ++i)
                            pins[i]->pinOrder = i;
                        SaveConfig(app.config);
                        RefreshState();
                    }
                }
                Render();
                return 0;
            }

            if (press >= 0 && press < (int)app.dockItems.size())
            {
                Item* it = app.dockItems[press];
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (it->IsFolder()) OpenFolder(it);
                else Launch(*it, ctrl);
            }
            return 0;
        }

        if (app.pressIndex >= 0)
        {
            int press = app.pressIndex;
            bool wasDrag = app.dragging;
            int slot = app.dropSlot;
            bool intoFolder = app.dropIntoFolder;
            int folderIndex = app.dropFolderIndex;
            POINT dropPos{ x, y };

            ReleaseCapture();
            if (app.hwnd) KillTimer(app.hwnd, TIMER_DRAG);
            app.pressIndex = -1;
            app.dragging = false;
            app.dragIndex = -1;
            app.dropSlot = -1;
            app.dropIntoFolder = false;
            app.dropFolderIndex = -1;
            app.tileShifts.clear();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));

            if (wasDrag)
            {
                if (press >= 0 && press < (int)app.visible.size())
                {
                    if (intoFolder && folderIndex >= 0 && folderIndex < (int)app.visible.size())
                    {
                        Item* src = app.visible[press];
                        Item* dst = app.visible[folderIndex];
                        MoveItem(src, dst);
                        SetStatus(L"Перемещено в «" + dst->name + L"».");
                    }
                    else if (slot >= 0)
                    {
                        auto* list = app.currentFolder ? &app.currentFolder->items
                                                       : &app.config.items;
                        if (press < (int)list->size())
                        {
                            Item moved = std::move((*list)[press]);
                            list->erase(list->begin() + press);
                            int at = slot;
                            if (at < 0) at = 0;
                            if (at > (int)list->size()) at = (int)list->size();
                            list->insert(list->begin() + at, std::move(moved));
                            SaveConfig(app.config);
                            RefreshState();
                            SetStatus(L"Порядок изменён.");
                        }
                    }
                    else if (app.dockBlock.right > app.dockBlock.left &&
                             PtInRect(&app.dockBlock, dropPos) && !app.visible[press]->pinned)
                    {
                        app.visible[press]->pinned = true;
                        app.visible[press]->pinOrder = NextPinOrder();
                        SaveConfig(app.config);
                        RefreshState();
                        SetStatus(L"Закреплено.");
                    }
                }
                Render();
                return 0;
            }

            if (press >= 0 && press < (int)app.visible.size())
            {
                app.selected = press;
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                Launch(*app.visible[press], ctrl);
            }
            return 0;
        }

        if (in(app.searchRect)) { app.searchFocus = true; Render(); return 0; }

        for (size_t i = 0; i < app.dockRects.size() && i < app.dockItems.size(); ++i)
        {
            if (in(app.dockRects[i]))
            {
                Item* it = app.dockItems[i];
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (it->IsFolder()) OpenFolder(it);
                else Launch(*it, ctrl);
                return 0;
            }
        }

        if (in(app.powerRect))
        {
            POINT pt{ app.powerRect.left, app.powerRect.bottom + (LONG)(6 * app.scale) };
            ClientToScreen(hwnd, &pt);
            ShowPowerMenu(pt);
            return 0;
        }
        if (in(app.addRect))
        {
            POINT pt{ app.addRect.left, app.addRect.bottom + (LONG)(6 * app.scale) };
            ClientToScreen(hwnd, &pt);
            ShowAddMenu(pt);
            return 0;
        }
        if (in(app.settingsRect)) { OpenSettings(); return 0; }
        if (in(app.closeRect)) { HideLauncher(); return 0; }
        if (app.currentFolder && in(app.backRect)) { BackOneLevel(); return 0; }

        for (size_t i = 0; i < app.tileRects.size() && i < app.visible.size(); ++i)
        {
            RECT& r = app.tileRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            {
                app.selected = (int)i;
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                Launch(*app.visible[i], ctrl);
                return 0;
            }
        }
        return 0;
    }

    case WM_CAPTURECHANGED:

        if (app.pressIndex >= 0 || app.pressDockIndex >= 0)
        {
            if (hwnd) KillTimer(hwnd, TIMER_DRAG);
            app.pressIndex = -1;
            app.dragging = false;
            app.dragIndex = -1;
            app.dropSlot = -1;
            app.dropIntoFolder = false;
            app.dropFolderIndex = -1;
            app.tileShifts.clear();
            app.pressDockIndex = -1;
            app.dockDragging = false;
            app.dockDragIndex = -1;
            app.dockDropSlot = -1;
            app.dockShifts.clear();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            Render();
        }
        return 0;

    case WM_RBUTTONUP:
    {
        if (g_overlayOpen) return 0;
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        for (size_t i = 0; i < app.dockRects.size() && i < app.dockItems.size(); ++i)
        {
            RECT& r = app.dockRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            {
                POINT pt;
                GetCursorPos(&pt);
                ShowItemMenu(app.dockItems[i], pt);
                return 0;
            }
        }
        for (size_t i = 0; i < app.tileRects.size() && i < app.visible.size(); ++i)
        {
            RECT& r = app.tileRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            {
                POINT pt;
                GetCursorPos(&pt);
                app.selected = (int)i;
                Render();
                ShowItemMenu(app.visible[i], pt);
                return 0;
            }
        }
        return 0;
    }

    case WM_KEYDOWN:
    {
        if (app.positioning)
        {
            if (wParam == VK_RETURN)
                ConfirmCustomPosition();
            else if (wParam == VK_ESCAPE)
                CancelCustomPosition();
            return 0;
        }

        if (g_overlayOpen) return 0;
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (wParam == VK_ESCAPE)
        {
            if (!app.query.empty()) { app.query.clear(); UpdateSearch(); }
            else if (app.currentFolder) BackOneLevel();
            else HideLauncher();
            return 0;
        }
        if (wParam == VK_RETURN)
        {
            ActivateSelected(ctrl);
            return 0;
        }
        if (wParam == VK_BACK)
        {
            if (!app.query.empty())
            {
                app.query.pop_back();
                UpdateSearch();
            }
            return 0;
        }
        if (wParam == VK_LEFT) { MoveSelection(-1, 0); return 0; }
        if (wParam == VK_RIGHT) { MoveSelection(1, 0); return 0; }
        if (wParam == VK_UP) { MoveSelection(0, -1); return 0; }
        if (wParam == VK_DOWN) { MoveSelection(0, 1); return 0; }
        return 0;
    }

    case WM_CHAR:
    {
        wchar_t c = (wchar_t)wParam;
        if (c >= 32 && c != 127)
        {
            app.query.push_back(c);
            UpdateSearch();
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_DRAG)
        {
            AnimateTileShifts();
            return 0;
        }
        if (wParam == TIMER_UI)
        {
            app.caretOn = !app.caretOn;
            if (!app.status.empty() && GetTickCount64() >= app.statusUntil)
                app.status.clear();
            if (IsWindowVisible(hwnd)) Render();
        }
        return 0;

    case WM_DROPFILES:
    {
        HDROP drop = (HDROP)wParam;
        POINT pt;
        DragQueryPoint(drop, &pt);
        UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i)
        {
            wchar_t path[MAX_PATH]{};
            if (DragQueryFileW(drop, i, path, MAX_PATH))
                AddPathFromDrop(path, pt);
        }
        DragFinish(drop);
        return 0;
    }

    case WM_CLOSE:
        app.running = false;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    case WM_NCHITTEST:
        return app.positioning ? HTCAPTION : HTCLIENT;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int)
{
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    // Служебный процесс: только низкоуровневый хук Win, без окна и трея.
    if (HasCommandArg(L"--winkey-helper"))
        return RunWinKeyHelper();

    app.config = LoadConfig();

    // Один экземпляр
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderLauncher.SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND existing = FindWindowW(kClassName, nullptr);
        if (existing) PostMessageW(existing, WM_APP_SHOW, 0, 0);
        CloseHandle(mutex);
        return 0;
    }

    GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    GdiplusStartup(&gdiToken, &gdiInput, nullptr);

    app.instance = instance;
    PreparePinnedIcons();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    app.scale = GetDpiForSystem() / 96.0f;
    app.layout = ComputeLayout((int)app.config.items.size(), false);
    app.width = (int)std::lround(app.layout.widthDip * app.scale);
    app.height = (int)std::lround(app.layout.heightDip * app.scale);
    RecreateSurface();

    app.hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kClassName, kWindowTitle, WS_POPUP,
        100, 100, app.width, app.height,
        nullptr, nullptr, instance, nullptr);

    if (!app.hwnd) return 1;

    InitTray();
    InitHotkey();
    EnsureWinKeyHelper();
    MigrateAutostart();
    ShowLauncher();
    StartAutoUpdateCheck();

    MSG msg;
    while (app.running && GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (app.hwnd) DestroyWindow(app.hwnd);
    RemoveTray();
    if (app.activeHotkey.size()) UnregisterHotKey(app.hwnd, HOTKEY_ID);
    if (app.memDC) DeleteDC(app.memDC);
    if (app.dib) DeleteObject(app.dib);
    GdiplusShutdown(gdiToken);
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return 0;
}
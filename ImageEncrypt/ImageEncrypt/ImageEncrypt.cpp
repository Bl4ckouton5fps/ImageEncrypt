#include <windows.h>
#include <commdlg.h>
#include <stdint.h>
#include <vector>
#include <string>
#include <random>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <iomanip>  

#pragma comment(lib, "comdlg32.lib")

#define IDC_EDIT_SEED      101
#define IDC_BTN_RANDSEED   102
#define IDC_BTN_OPEN_BMP   103
#define IDC_BTN_ENCRYPT    104
#define IDC_BTN_OPEN_SIF   105
#define IDC_BTN_DECRYPT    106
#define IDC_STATUS         107

static std::wstring s2ws(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), len);
    return out;
}
static std::string ws2s(const std::wstring& ws) {
    if (ws.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), out.data(), len, nullptr, nullptr);
    return out;
}

static void SetStatus(HWND hDlg, const std::wstring& msg) {
    SetWindowTextW(GetDlgItem(hDlg, IDC_STATUS), msg.c_str());
}

static uint32_t adler32(const uint8_t* data, size_t len) {
    const uint32_t MOD = 65521;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) { a += data[i]; if (a >= MOD) a -= MOD; b += a; b %= MOD; }
    return (b << 16) | a;
}

static uint64_t fnv1a64(const std::string& s) {
    const uint64_t OFF = 14695981039346656037ULL;
    const uint64_t PRIME = 1099511628211ULL;
    uint64_t h = OFF;
    for (unsigned char c : s) { h ^= c; h *= PRIME; }
    return h;
}

#pragma pack(push, 1)
struct SIFHeader {
    uint32_t magic;     
    uint32_t width;
    uint32_t height;
    uint16_t bpp;       
    uint32_t dataSize;  
    uint32_t checksum;  
};
#pragma pack(pop)

static bool SaveFileDialog(HWND owner, const wchar_t* filter, const wchar_t* defExt, std::wstring& outPath) {
    wchar_t fileName[MAX_PATH] = L"";
    OPENFILENAMEW ofn{ sizeof(ofn) };
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter; 
    ofn.lpstrDefExt = defExt;
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) { outPath = fileName; return true; }
    return false;
}
static bool OpenFileDialog(HWND owner, const wchar_t* filter, std::wstring& outPath) {
    wchar_t fileName[MAX_PATH] = L"";
    OPENFILENAMEW ofn{ sizeof(ofn) };
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter; 
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) { outPath = fileName; return true; }
    return false;
}


#pragma pack(push, 1)
struct BMPFILEHEADER {
    uint16_t bfType;      
    uint32_t bfSize;
    uint16_t bfReserved1;
    uint16_t bfReserved2;
    uint32_t bfOffBits;
};
struct BMPINFOHEADER {
    uint32_t biSize;     
    int32_t  biWidth;
    int32_t  biHeight;
    uint16_t biPlanes;    
    uint16_t biBitCount;  
    uint32_t biCompression; 
    uint32_t biSizeImage;   
    int32_t  biXPelsPerMeter;
    int32_t  biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;
};
#pragma pack(pop)

struct BMP {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> pixels; 
};

static bool LoadBMP24(const std::wstring& path, BMP& out, std::wstring& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = L"Failed to open BMP."; return false; }
    BMPFILEHEADER fh{};
    BMPINFOHEADER ih{};
    f.read(reinterpret_cast<char*>(&fh), sizeof(fh));
    f.read(reinterpret_cast<char*>(&ih), sizeof(ih));
    if (!f || fh.bfType != 0x4D42) { err = L"Not a BMP file."; return false; }
    if (ih.biBitCount != 24 || ih.biCompression != 0) { err = L"Only 24-bit uncompressed BMP supported."; return false; }
    if (ih.biWidth <= 0 || ih.biHeight <= 0) { err = L"Unsupported BMP dimensions."; return false; }

    const uint32_t w = (uint32_t)ih.biWidth;
    const uint32_t h = (uint32_t)ih.biHeight;
    const uint32_t rowSizeFile = ((w * 3 + 3) / 4) * 4; 
    const uint32_t dataSizeFile = rowSizeFile * h;

    f.seekg(fh.bfOffBits, std::ios::beg);
    std::vector<uint8_t> raw(dataSizeFile);
    f.read(reinterpret_cast<char*>(raw.data()), dataSizeFile);
    if (!f) { err = L"Failed reading BMP pixel data."; return false; }

    
    std::vector<uint8_t> pixels(w * h * 3);
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t srcY = h - 1 - y;
        const uint8_t* src = raw.data() + srcY * rowSizeFile;
        uint8_t* dst = pixels.data() + (y * w * 3);
        memcpy(dst, src, w * 3);
    }

    out.w = w; out.h = h; out.pixels = std::move(pixels);
    return true;
}

static bool SaveBMP24(const std::wstring& path, const BMP& bmp, std::wstring& err) {
    const uint32_t w = bmp.w, h = bmp.h;
    if (w == 0 || h == 0 || bmp.pixels.size() != w * h * 3) { err = L"Invalid BMP buffer."; return false; }

    const uint32_t rowSizeFile = ((w * 3 + 3) / 4) * 4;
    const uint32_t dataSizeFile = rowSizeFile * h;

    BMPFILEHEADER fh{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(BMPFILEHEADER) + sizeof(BMPINFOHEADER);
    fh.bfSize = fh.bfOffBits + dataSizeFile;

    BMPINFOHEADER ih{};
    ih.biSize = sizeof(BMPINFOHEADER);
    ih.biWidth = (int32_t)w;
    ih.biHeight = (int32_t)h; 
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biCompression = 0;
    ih.biSizeImage = dataSizeFile;

    std::vector<uint8_t> raw(dataSizeFile, 0);
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t dstY = h - 1 - y;
        uint8_t* dst = raw.data() + dstY * rowSizeFile;
        const uint8_t* src = bmp.pixels.data() + y * w * 3;
        memcpy(dst, src, w * 3);
    }

    std::ofstream f(path, std::ios::binary);
    if (!f) { err = L"Failed to create BMP."; return false; }
    f.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    f.write(reinterpret_cast<const char*>(&ih), sizeof(ih));
    f.write(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (!f) { err = L"Write error saving BMP."; return false; }
    return true;
}

static void encrypt_pixels_inplace(std::vector<uint8_t>& px, uint32_t w, uint32_t h, const std::string& seed) {
    const size_t nPix = (size_t)w * h; 
    std::mt19937_64 rng(fnv1a64(seed));

    std::vector<uint32_t> perm(nPix);
    for (size_t i = 0; i < nPix; ++i) perm[i] = (uint32_t)i;
    for (size_t i = nPix; i > 1; --i) {
        std::uniform_int_distribution<uint64_t> dist(0, (uint64_t)i - 1);
        size_t j = (size_t)dist(rng);
        std::swap(perm[i - 1], perm[j]);
    }

    
    std::vector<uint8_t> tmp(px.size());
    for (size_t i = 0; i < nPix; ++i) {
        size_t srcIdx = i * 3;
        size_t dstIdx = (size_t)perm[i] * 3;
        tmp[dstIdx + 0] = px[srcIdx + 0];
        tmp[dstIdx + 1] = px[srcIdx + 1];
        tmp[dstIdx + 2] = px[srcIdx + 2];
    }
    px.swap(tmp);

    for (size_t i = 0; i < px.size(); ++i) {
        uint8_t rbyte = (uint8_t)(rng() & 0xFF);
        px[i] ^= rbyte;
    }
}

static void decrypt_pixels_inplace(std::vector<uint8_t>& px, uint32_t w, uint32_t h, const std::string& seed) {
    const size_t nPix = (size_t)w * h;
    std::mt19937_64 rng(fnv1a64(seed));

    std::vector<uint32_t> perm(nPix);
    for (size_t i = 0; i < nPix; ++i) perm[i] = (uint32_t)i;
    for (size_t i = nPix; i > 1; --i) {
        std::uniform_int_distribution<uint64_t> dist(0, (uint64_t)i - 1);
        size_t j = (size_t)dist(rng);
        std::swap(perm[i - 1], perm[j]);
    }

    for (size_t i = 0; i < px.size(); ++i) {
        uint8_t rbyte = (uint8_t)(rng() & 0xFF);
        px[i] ^= rbyte;
    }

    std::vector<uint32_t> inv(nPix);
    for (size_t i = 0; i < nPix; ++i) inv[perm[i]] = (uint32_t)i;

    std::vector<uint8_t> tmp(px.size());
    for (size_t i = 0; i < nPix; ++i) {
        size_t srcIdx = i * 3;
        size_t dstIdx = (size_t)inv[i] * 3;
        tmp[dstIdx + 0] = px[srcIdx + 0];
        tmp[dstIdx + 1] = px[srcIdx + 1];
        tmp[dstIdx + 2] = px[srcIdx + 2];
    }
    px.swap(tmp);
}

static bool SaveSIF(const std::wstring& path, uint32_t w, uint32_t h, const std::vector<uint8_t>& encrypted, uint32_t checksum, std::wstring& err) {
    SIFHeader hdr{};
    hdr.magic = 0x31464953;
    hdr.width = w;
    hdr.height = h;
    hdr.bpp = 24;
    hdr.dataSize = (uint32_t)encrypted.size();
    hdr.checksum = checksum;

    std::ofstream f(path, std::ios::binary);
    if (!f) { err = L"Failed to create SIF."; return false; }
    f.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    f.write(reinterpret_cast<const char*>(encrypted.data()), encrypted.size());
    if (!f) { err = L"Write error saving SIF."; return false; }
    return true;
}

static bool LoadSIF(const std::wstring& path, SIFHeader& hdr, std::vector<uint8_t>& data, std::wstring& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = L"Failed to open SIF."; return false; }
    f.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!f || hdr.magic != 0x31464953 || hdr.bpp != 24) { err = L"Invalid SIF."; return false; }
    data.resize(hdr.dataSize);
    f.read(reinterpret_cast<char*>(data.data()), data.size());
    if (!f) { err = L"SIF read error."; return false; }
    return true;
}

static std::string RandomSeedHex(size_t bytes = 16) {
    std::random_device rd;
    std::mt19937 rng(rd());
    std::uniform_int_distribution<int> dist(0, 255);
    std::ostringstream oss;
    for (size_t i = 0; i < bytes; ++i) {
        int v = dist(rng);
        oss << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << v;
    }
    return oss.str();
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static HWND hEditSeed, hBtnRand, hBtnOpenBmp, hBtnEncrypt, hBtnOpenSif, hBtnDecrypt, hStatus;

    switch (msg) {
    case WM_CREATE: {
        CreateWindowW(L"STATIC", L"Seed / Passphrase:", WS_CHILD | WS_VISIBLE,
            10, 10, 150, 20, hWnd, nullptr, nullptr, nullptr);
        hEditSeed = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            10, 32, 360, 24, hWnd, (HMENU)IDC_EDIT_SEED, nullptr, nullptr);
        hBtnRand = CreateWindowW(L"BUTTON", L"Random Seed", WS_CHILD | WS_VISIBLE,
            380, 32, 120, 24, hWnd, (HMENU)IDC_BTN_RANDSEED, nullptr, nullptr);

        hBtnOpenBmp = CreateWindowW(L"BUTTON", L"Open BMP…", WS_CHILD | WS_VISIBLE,
            10, 70, 120, 28, hWnd, (HMENU)IDC_BTN_OPEN_BMP, nullptr, nullptr);
        hBtnEncrypt = CreateWindowW(L"BUTTON", L"Encrypt → .sif", WS_CHILD | WS_VISIBLE,
            140, 70, 140, 28, hWnd, (HMENU)IDC_BTN_ENCRYPT, nullptr, nullptr);

        hBtnOpenSif = CreateWindowW(L"BUTTON", L"Open .sif…", WS_CHILD | WS_VISIBLE,
            10, 110, 120, 28, hWnd, (HMENU)IDC_BTN_OPEN_SIF, nullptr, nullptr);
        hBtnDecrypt = CreateWindowW(L"BUTTON", L"Decrypt → .bmp", WS_CHILD | WS_VISIBLE,
            140, 110, 140, 28, hWnd, (HMENU)IDC_BTN_DECRYPT, nullptr, nullptr);

        hStatus = CreateWindowW(L"STATIC", L"Ready.", WS_CHILD | WS_VISIBLE,
            10, 160, 560, 24, hWnd, (HMENU)IDC_STATUS, nullptr, nullptr);

        SetStatus(hWnd, L"Choose an action. Only 24-bit BMP is supported.");
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == IDC_BTN_RANDSEED) {
            std::string rs = RandomSeedHex(16);
            SetWindowTextW(hEditSeed, s2ws(rs).c_str());
            SetStatus(hWnd, L"Random seed generated.");
        }
        else if (id == IDC_BTN_OPEN_BMP) {
            std::wstring inPath;
            if (!OpenFileDialog(hWnd, L"BMP Files\0*.bmp\0All Files\0*.*\0", inPath)) return 0;
            SetStatus(hWnd, L"Loaded BMP: " + inPath);
            SetPropW(hWnd, L"LAST_BMP", (HANDLE)new std::wstring(inPath));
        }
        else if (id == IDC_BTN_ENCRYPT) {
            wchar_t seedW[512]; GetWindowTextW(hEditSeed, seedW, 512);
            std::string seed = ws2s(seedW);
            if (seed.empty()) { SetStatus(hWnd, L"Enter a seed first."); return 0; }

            std::wstring* pBMP = (std::wstring*)GetPropW(hWnd, L"LAST_BMP");
            std::wstring bmpPath;
            if (pBMP) bmpPath = *pBMP;
            if (bmpPath.empty()) {
                if (!OpenFileDialog(hWnd, L"BMP Files\0*.bmp\0All Files\0*.*\0", bmpPath)) return 0;
            }

            BMP bmp; std::wstring err;
            if (!LoadBMP24(bmpPath, bmp, err)) { SetStatus(hWnd, L"Error: " + err); return 0; }

            std::vector<uint8_t> work = bmp.pixels;
            uint32_t checksum = adler32(work.data(), work.size());
            encrypt_pixels_inplace(work, bmp.w, bmp.h, seed);

            std::wstring outPath;
            if (!SaveFileDialog(hWnd, L"SIF Files\0*.sif\0All Files\0*.*\0", L"sif", outPath)) return 0;
            if (!SaveSIF(outPath, bmp.w, bmp.h, work, checksum, err)) { SetStatus(hWnd, L"Error: " + err); return 0; }

            SetStatus(hWnd, L"Encrypted → " + outPath);
        }
        else if (id == IDC_BTN_OPEN_SIF) {
            std::wstring inPath;
            if (!OpenFileDialog(hWnd, L"SIF Files\0*.sif\0All Files\0*.*\0", inPath)) return 0;
            SetStatus(hWnd, L"Loaded SIF: " + inPath);
            SetPropW(hWnd, L"LAST_SIF", (HANDLE)new std::wstring(inPath));
        }
        else if (id == IDC_BTN_DECRYPT) {
            wchar_t seedW[512]; GetWindowTextW(hEditSeed, seedW, 512);
            std::string seed = ws2s(seedW);
            if (seed.empty()) { SetStatus(hWnd, L"Enter a seed first."); return 0; }

            std::wstring* pSIF = (std::wstring*)GetPropW(hWnd, L"LAST_SIF");
            std::wstring sifPath;
            if (pSIF) sifPath = *pSIF;
            if (sifPath.empty()) {
                if (!OpenFileDialog(hWnd, L"SIF Files\0*.sif\0All Files\0*.*\0", sifPath)) return 0;
            }

            SIFHeader hdr{}; std::vector<uint8_t> enc; std::wstring err;
            if (!LoadSIF(sifPath, hdr, enc, err)) { SetStatus(hWnd, L"Error: " + err); return 0; }

            decrypt_pixels_inplace(enc, hdr.width, hdr.height, seed);

            uint32_t calc = adler32(enc.data(), enc.size());
            if (calc != hdr.checksum) {
                SetStatus(hWnd, L"Warning: checksum mismatch (wrong seed?) — saving anyway.");
            }
            else {
                SetStatus(hWnd, L"Checksum OK. Choose where to save BMP.");
            }

            BMP bmp; bmp.w = hdr.width; bmp.h = hdr.height; bmp.pixels = std::move(enc);

            std::wstring outPath;
            if (!SaveFileDialog(hWnd, L"BMP Files\0*.bmp\0All Files\0*.*\0", L"bmp", outPath)) return 0;
            if (!SaveBMP24(outPath, bmp, err)) { SetStatus(hWnd, L"Error: " + err); return 0; }

            SetPropW(hWnd, L"LAST_BMP", (HANDLE)new std::wstring(outPath));
            SetStatus(hWnd, L"Decrypted → " + outPath);
        }
        return 0;
    }
    case WM_DESTROY: {
        auto p1 = (std::wstring*)GetPropW(hWnd, L"LAST_BMP");
        if (p1) { RemovePropW(hWnd, L"LAST_BMP"); delete p1; }
        auto p2 = (std::wstring*)GetPropW(hWnd, L"LAST_SIF");
        if (p2) { RemovePropW(hWnd, L"LAST_SIF"); delete p2; }
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

int APIENTRY wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    const wchar_t* CLASS_NAME = L"SeedImageWinClass";
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = CLASS_NAME;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);

    if (!RegisterClassW(&wc)) return 0;

    HWND hWnd = CreateWindowExW(
        0, CLASS_NAME, L"Seed Image Format (BMP <-> SIF)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 540, 230,
        nullptr, nullptr, hInst, nullptr);

    if (!hWnd) return 0;

    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

// Pictures for the Themes page: decoded with Windows Imaging Component (PNG, JPG, BMP, GIF, TIFF, and
// WebP / HEIC when Windows has those codecs) and picked with the normal Windows "open" dialog.
#include "winutil.h"
#include "../core/common.h"
#include <wincodec.h>
#include <shobjidl.h>
#include <algorithm>
#include <cmath>

namespace sp {

using namespace win;

namespace {

// Spelled out here so the build doesn't depend on which GUIDs the import libraries define.
const GUID kClsidWicFactory = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
const IID kIidWicFactory = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
const GUID kWicFormatRgba = {0xf5c7ad2d, 0x6a8d, 0x43dd, {0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9}};
const GUID kClsidFileOpenDialog = {0xdc1c5a9c, 0xe88a, 0x4dde, {0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}};
const IID kIidFileOpenDialog = {0xd57c7288, 0xd4ad, 0x4768, {0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}};

template <class T> void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

} // namespace

bool LoadImageRGBA(const std::string& path, int maxSide, std::vector<unsigned char>* rgba, int* w, int* h) {
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);   // called on its own thread
    bool ok = false;
    IWICImagingFactory* f = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    do {
        if (FAILED(CoCreateInstance(kClsidWicFactory, nullptr, CLSCTX_INPROC_SERVER, kIidWicFactory, (void**)&f)) || !f) break;
        if (FAILED(f->CreateDecoderFromFilename(W(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) || !dec) break;
        if (FAILED(dec->GetFrame(0, &frame)) || !frame) break;
        UINT fw = 0, fh = 0;
        if (FAILED(frame->GetSize(&fw, &fh)) || !fw || !fh || fw > 40000 || fh > 40000) break;
        UINT tw = fw, th = fh;
        if (maxSide > 0 && std::max(fw, fh) > (UINT)maxSide) {   // big photos are shrunk: faster, and less memory
            double k = (double)maxSide / std::max(fw, fh);
            tw = std::max<UINT>(1, (UINT)std::lround(fw * k));
            th = std::max<UINT>(1, (UINT)std::lround(fh * k));
        }
        IWICBitmapSource* src = frame;
        if (tw != fw || th != fh) {
            if (FAILED(f->CreateBitmapScaler(&scaler)) || !scaler ||
                FAILED(scaler->Initialize(frame, tw, th, WICBitmapInterpolationModeFant)))
                break;
            src = scaler;
        }
        if (FAILED(f->CreateFormatConverter(&conv)) || !conv ||
            FAILED(conv->Initialize(src, kWicFormatRgba, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            break;
        rgba->assign((size_t)tw * th * 4, 0);
        if (FAILED(conv->CopyPixels(nullptr, tw * 4, (UINT)rgba->size(), rgba->data()))) break;
        *w = (int)tw;
        *h = (int)th;
        ok = true;
    } while (false);
    SafeRelease(conv);
    SafeRelease(scaler);
    SafeRelease(frame);
    SafeRelease(dec);
    SafeRelease(f);
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) rgba->clear();
    return ok;
}

bool PickImageFile(std::string* path) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(kClsidFileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, kIidFileOpenDialog, (void**)&d)) || !d) return false;
    COMDLG_FILTERSPEC spec[] = {{L"Pictures", L"*.png;*.jpg;*.jpeg;*.jfif;*.bmp;*.gif;*.webp;*.tif;*.tiff;*.heic"},
                                {L"All files", L"*.*"}};
    d->SetFileTypes(2, spec);
    d->SetTitle(L"Choose a background picture for XXX-TOOLS");
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
    bool ok = false;
    if (SUCCEEDED(d->Show(g_mainWnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(d->GetResult(&item)) && item) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                *path = U(p);
                CoTaskMemFree(p);
                ok = true;
            }
            item->Release();
        }
    }
    d->Release();
    return ok;
}

bool CopyFileUtf8(const std::string& from, const std::string& to) { return CopyFileW(W(from).c_str(), W(to).c_str(), FALSE) != FALSE; }
void DeleteFileUtf8(const std::string& path) { DeleteFileW(W(path).c_str()); }

} // namespace sp

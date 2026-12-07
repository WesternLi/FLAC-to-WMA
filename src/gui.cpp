// gui.cpp - FLAC -> WMA 转换器 GUI
//
// Win32 界面：文件列表、转换选项、进度显示、后台线程转换、拖放添加。
// 转换核心见 convert.h / wma_write.h / pcm_decode.h / flac_meta.h。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <atomic>
#include <string>
#include <vector>

#include "convert.h"
#include "flac_meta.h"
#include "pcm_decode.h"
#include "util.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

// ---- 控件 ID ----
enum {
    IDC_LIST = 100,
    IDC_ADDFILES,
    IDC_ADDFOLDER,
    IDC_REMOVE,
    IDC_CLEAR,
    IDC_START,
    IDC_STOP,
    IDC_OPENOUT,
    IDC_RADIO_SAME,
    IDC_RADIO_CUSTOM,
    IDC_EDIT_OUTDIR,
    IDC_BROWSE,
    IDC_CHK_TAGS,
    IDC_CHK_COVER,
    IDC_CHK_OVERWRITE,
    IDC_CHK_LOSSY,
    IDC_PROGRESS,
    IDC_STATUS,
};

// ---- 自定义消息 ----
#define WM_APP_ITEM_DONE (WM_APP + 1)
#define WM_APP_ALL_DONE (WM_APP + 2)
#define WM_APP_PROGRESS (WM_APP + 3)

struct GuiItem {
    std::wstring path;
    double duration = 0.0;
    uint64_t size = 0;
    std::wstring status = L"等待";
};

static HINSTANCE g_hInst;
static HWND g_hWnd, g_hList, g_hStatus, g_hProgress, g_hOutDir;
static std::vector<GuiItem> g_items;
static std::atomic<bool> g_cancel{false};
static std::atomic<bool> g_running{false};
static std::wstring g_outDir;  // 自定义输出目录

static void SetStatus(const std::wstring& s) {
    if (g_hStatus) SetWindowTextW(g_hStatus, s.c_str());
}

static void UpdateButtons() {
    bool running = g_running.load();
    EnableWindow(GetDlgItem(g_hWnd, IDC_ADDFILES), !running);
    EnableWindow(GetDlgItem(g_hWnd, IDC_ADDFOLDER), !running);
    EnableWindow(GetDlgItem(g_hWnd, IDC_REMOVE), !running && !g_items.empty());
    EnableWindow(GetDlgItem(g_hWnd, IDC_CLEAR), !running && !g_items.empty());
    EnableWindow(GetDlgItem(g_hWnd, IDC_START), !running && !g_items.empty());
    EnableWindow(GetDlgItem(g_hWnd, IDC_STOP), running);
}

static void RefreshList() {
    ListView_DeleteAllItems(g_hList);
    for (size_t i = 0; i < g_items.size(); i++) {
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = (int)i;
        it.pszText = (LPWSTR)PathFileName(g_items[i].path).c_str();
        ListView_InsertItem(g_hList, &it);

        wchar_t buf[64];
        swprintf(buf, 64, L"%s", FormatClock(g_items[i].duration).c_str());
        ListView_SetItemText(g_hList, (int)i, 1, buf);
        swprintf(buf, 64, L"%s", g_items[i].size ? FormatSize(g_items[i].size).c_str() : L"");
        ListView_SetItemText(g_hList, (int)i, 2, buf);
        ListView_SetItemText(g_hList, (int)i, 3, (LPWSTR)g_items[i].status.c_str());
    }
    UpdateButtons();
}

static void AddFiles(const std::vector<std::wstring>& files) {
    for (const auto& f : files) {
        if (PathExtLower(f) != L".flac") continue;
        bool dup = false;
        for (const auto& it : g_items)
            if (_wcsicmp(it.path.c_str(), f.c_str()) == 0) dup = true;
        if (dup) continue;

        GuiItem item;
        item.path = f;
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &fad))
            item.size = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        FlacInfo info;
        std::wstring err;
        if (FlacReadInfo(f, info, err)) item.duration = info.DurationSec();
        g_items.push_back(item);
    }
    RefreshList();
}

// 文件选择对话框
static std::vector<std::wstring> OpenFileDialog() {
    std::vector<std::wstring> result;
    wchar_t buf[32768] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hWnd;
    ofn.lpstrFilter = L"FLAC 音频 (*.flac)\0*.flac\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = 32768;
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return result;
    // 多选：第一个是目录，后续是文件名
    wchar_t* p = buf;
    std::wstring dir = p;
    p += dir.size() + 1;
    if (*p == 0) {
        result.push_back(dir);
    } else {
        while (*p) {
            result.push_back(PathJoin(dir, p));
            p += wcslen(p) + 1;
        }
    }
    return result;
}

// 文件夹选择对话框
static std::wstring BrowseFolderDialog() {
    BROWSEINFOW bi = {};
    bi.hwndOwner = g_hWnd;
    bi.lpszTitle = L"选择包含 FLAC 文件的文件夹";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return L"";
    wchar_t path[MAX_PATH] = L"";
    SHGetPathFromIDListW(pidl, path);
    CoTaskMemFree(pidl);
    return path;
}

// 递归收集文件夹下的 .flac
static void CollectFlac(const std::wstring& dir, std::vector<std::wstring>& out) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(PathJoin(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring full = PathJoin(dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            CollectFlac(full, out);
        } else if (_wcsicmp(PathExtLower(full).c_str(), L".flac") == 0) {
            out.push_back(full);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static bool GetCustomOutDir() {
    wchar_t buf[MAX_PATH] = L"";
    GetWindowTextW(g_hOutDir, buf, MAX_PATH);
    g_outDir = TrimW(buf);
    return !g_outDir.empty();
}

// 后台转换线程
static DWORD WINAPI WorkerProc(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ConvertOptions opt;
    opt.writeTags = IsDlgButtonChecked(g_hWnd, IDC_CHK_TAGS) == BST_CHECKED;
    opt.writeCover = IsDlgButtonChecked(g_hWnd, IDC_CHK_COVER) == BST_CHECKED;
    opt.overwrite = IsDlgButtonChecked(g_hWnd, IDC_CHK_OVERWRITE) == BST_CHECKED;
    opt.allowLossy = IsDlgButtonChecked(g_hWnd, IDC_CHK_LOSSY) == BST_CHECKED;
    if (IsDlgButtonChecked(g_hWnd, IDC_RADIO_CUSTOM) == BST_CHECKED) opt.outDir = g_outDir;

    int total = (int)g_items.size();
    int done = 0, okCount = 0;
    for (size_t i = 0; i < g_items.size(); i++) {
        if (g_cancel.load()) break;
        int idx = (int)i;
        PostMessageW(g_hWnd, WM_APP_PROGRESS, (WPARAM)idx, (LPARAM)-1);

        ConvertResult r = ConvertFlacToWma(g_items[i].path, opt, [&, idx](double frac) -> bool {
            if (g_cancel.load()) return false;
            if (frac >= 0) {
                int pct = (int)(frac * 100);
                PostMessageW(g_hWnd, WM_APP_PROGRESS, (WPARAM)idx, (LPARAM)pct);
            }
            return true;
        });

        done++;
        if (r.ok) okCount++;
        std::wstring* status = new std::wstring();
        if (r.ok) {
            *status = L"完成 (" + r.codecName + L")";
            if (!r.error.empty()) *status += L" ⚠";
        } else if (r.cancelled) {
            *status = L"已取消";
        } else {
            *status = L"失败: " + r.error;
        }
        PostMessageW(g_hWnd, WM_APP_ITEM_DONE, (WPARAM)idx, (LPARAM)status);
        PostMessageW(g_hWnd, WM_APP_PROGRESS, (WPARAM)-1, (LPARAM)(done * 100 / (total ? total : 1)));
    }

    CoUninitialize();
    PostMessageW(g_hWnd, WM_APP_ALL_DONE, (WPARAM)okCount, (LPARAM)total);
    return 0;
}

static void StartConversion() {
    if (g_running.load() || g_items.empty()) return;
    if (IsDlgButtonChecked(g_hWnd, IDC_RADIO_CUSTOM) == BST_CHECKED && !GetCustomOutDir()) {
        MessageBoxW(g_hWnd, L"请填写自定义输出目录，或选择“与源文件相同”。", L"提示", MB_ICONWARNING);
        return;
    }
    g_cancel = false;
    g_running = true;
    UpdateButtons();
    SendMessageW(g_hProgress, PBM_SETRANGE32, 0, 100);
    SendMessageW(g_hProgress, PBM_SETPOS, 0, 0);
    SetStatus(L"正在转换...");
    HANDLE h = CreateThread(nullptr, 0, WorkerProc, nullptr, 0, nullptr);
    if (h) CloseHandle(h);
}

// ---- 窗口过程 ----
static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hWnd = hWnd;
            HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

            auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w,
                          int h, int id) -> HWND {
                HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                                         hWnd, (HMENU)(INT_PTR)id, g_hInst, nullptr);
                SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
                return c;
            };

            mk(L"BUTTON", L"添加文件...", 0, 10, 10, 100, 28, IDC_ADDFILES);
            mk(L"BUTTON", L"添加文件夹...", 0, 116, 10, 110, 28, IDC_ADDFOLDER);
            mk(L"BUTTON", L"移除", 0, 232, 10, 70, 28, IDC_REMOVE);
            mk(L"BUTTON", L"清空", 0, 308, 10, 70, 28, IDC_CLEAR);
            mk(L"BUTTON", L"打开输出目录", 0, 384, 10, 110, 28, IDC_OPENOUT);
            mk(L"BUTTON", L"开始转换", BS_DEFPUSHBUTTON, 620, 10, 110, 30, IDC_START);
            mk(L"BUTTON", L"停止", 0, 736, 10, 80, 30, IDC_STOP);

            mk(L"BUTTON", L"输出目录", BS_GROUPBOX, 10, 46, 806, 52, -1);
            mk(L"BUTTON", L"与源文件相同", BS_AUTORADIOBUTTON | WS_GROUP, 24, 66, 130, 22,
               IDC_RADIO_SAME);
            mk(L"BUTTON", L"指定目录:", BS_AUTORADIOBUTTON, 160, 66, 90, 22, IDC_RADIO_CUSTOM);
            g_hOutDir = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 252, 65, 430, 24, IDC_EDIT_OUTDIR);
            mk(L"BUTTON", L"浏览...", 0, 688, 64, 70, 26, IDC_BROWSE);
            CheckRadioButton(hWnd, IDC_RADIO_SAME, IDC_RADIO_CUSTOM, IDC_RADIO_SAME);

            mk(L"BUTTON", L"选项", BS_GROUPBOX, 10, 104, 806, 46, -1);
            mk(L"BUTTON", L"写入标签", BS_AUTOCHECKBOX, 24, 124, 100, 22, IDC_CHK_TAGS);
            mk(L"BUTTON", L"写入封面", BS_AUTOCHECKBOX, 130, 124, 100, 22, IDC_CHK_COVER);
            mk(L"BUTTON", L"覆盖已存在文件", BS_AUTOCHECKBOX, 236, 124, 140, 22, IDC_CHK_OVERWRITE);
            mk(L"BUTTON", L"允许降级为 WMA 有损（无损不可用时）", BS_AUTOCHECKBOX, 382, 124, 300, 22,
               IDC_CHK_LOSSY);
            CheckDlgButton(hWnd, IDC_CHK_TAGS, BST_CHECKED);
            CheckDlgButton(hWnd, IDC_CHK_COVER, BST_CHECKED);

            g_hProgress = mk(PROGRESS_CLASS, L"", 0, 10, 158, 806, 18, IDC_PROGRESS);
            SendMessageW(g_hProgress, PBM_SETRANGE32, 0, 100);

            // 列表
            g_hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEW, L"",
                                      WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                                          LVS_SHOWSELALWAYS,
                                      10, 182, 806, 330, hWnd, (HMENU)(INT_PTR)IDC_LIST, g_hInst,
                                      nullptr);
            SendMessageW(g_hList, WM_SETFONT, (WPARAM)font, TRUE);
            ListView_SetExtendedListViewStyle(g_hList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
            LVCOLUMNW col = {};
            col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            col.pszText = (LPWSTR)L"文件";
            col.cx = 400;
            ListView_InsertColumn(g_hList, 0, &col);
            col.pszText = (LPWSTR)L"时长";
            col.cx = 80;
            ListView_InsertColumn(g_hList, 1, &col);
            col.pszText = (LPWSTR)L"大小";
            col.cx = 90;
            ListView_InsertColumn(g_hList, 2, &col);
            col.pszText = (LPWSTR)L"状态";
            col.cx = 220;
            ListView_InsertColumn(g_hList, 3, &col);

            g_hStatus = mk(L"STATIC", L"就绪。请添加 FLAC 文件。", 0, 10, 518, 806, 22, IDC_STATUS);

            DragAcceptFiles(hWnd, TRUE);
            UpdateButtons();
            return 0;
        }

        case WM_SIZE: {
            int w = LOWORD(lParam), h = HIWORD(lParam);
            if (g_hList) MoveWindow(g_hList, 10, 182, w - 20, h - 200, TRUE);
            if (g_hStatus) MoveWindow(g_hStatus, 10, h - 32, w - 20, 22, TRUE);
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            switch (id) {
                case IDC_ADDFILES: {
                    auto files = OpenFileDialog();
                    AddFiles(files);
                    break;
                }
                case IDC_ADDFOLDER: {
                    std::wstring dir = BrowseFolderDialog();
                    if (!dir.empty()) {
                        std::vector<std::wstring> files;
                        CollectFlac(dir, files);
                        AddFiles(files);
                        SetStatus(L"添加了 " + std::to_wstring(files.size()) + L" 个 FLAC 文件。");
                    }
                    break;
                }
                case IDC_REMOVE: {
                    int sel = ListView_GetNextItem(g_hList, -1, LVNI_SELECTED);
                    if (sel >= 0 && sel < (int)g_items.size()) {
                        g_items.erase(g_items.begin() + sel);
                        RefreshList();
                    }
                    break;
                }
                case IDC_CLEAR:
                    g_items.clear();
                    RefreshList();
                    SetStatus(L"已清空列表。");
                    break;
                case IDC_BROWSE: {
                    std::wstring dir = BrowseFolderDialog();
                    if (!dir.empty()) {
                        SetWindowTextW(g_hOutDir, dir.c_str());
                        CheckRadioButton(hWnd, IDC_RADIO_SAME, IDC_RADIO_CUSTOM, IDC_RADIO_CUSTOM);
                    }
                    break;
                }
                case IDC_OPENOUT: {
                    std::wstring dir;
                    if (IsDlgButtonChecked(hWnd, IDC_RADIO_CUSTOM) == BST_CHECKED) dir = g_outDir;
                    if (dir.empty() && !g_items.empty()) dir = PathDirectory(g_items[0].path);
                    if (!dir.empty()) ShellExecuteW(hWnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                }
                case IDC_START:
                    StartConversion();
                    break;
                case IDC_STOP:
                    g_cancel = true;
                    SetStatus(L"正在停止...");
                    break;
            }
            return 0;
        }

        case WM_APP_PROGRESS: {
            int idx = (int)wParam;
            int pct = (int)lParam;
            if (idx == -1) {
                SendMessageW(g_hProgress, PBM_SETPOS, pct, 0);
            } else if (idx < (int)g_items.size()) {
                if (pct < 0) {
                    g_items[idx].status = L"转换中...";
                    ListView_SetItemText(g_hList, idx, 3, (LPWSTR)g_items[idx].status.c_str());
                } else {
                    g_items[idx].status = L"转换中 " + std::to_wstring(pct) + L"%";
                    ListView_SetItemText(g_hList, idx, 3, (LPWSTR)g_items[idx].status.c_str());
                }
            }
            return 0;
        }

        case WM_APP_ITEM_DONE: {
            int idx = (int)wParam;
            std::wstring* status = (std::wstring*)lParam;
            if (idx < (int)g_items.size() && status) {
                g_items[idx].status = *status;
                ListView_SetItemText(g_hList, idx, 3, (LPWSTR)g_items[idx].status.c_str());
            }
            delete status;
            return 0;
        }

        case WM_APP_ALL_DONE: {
            int ok = (int)wParam, total = (int)lParam;
            g_running = false;
            UpdateButtons();
            if (g_cancel.load())
                SetStatus(L"已停止。完成 " + std::to_wstring(ok) + L"/" + std::to_wstring(total) + L" 个文件。");
            else
                SetStatus(L"全部完成：成功 " + std::to_wstring(ok) + L"/" + std::to_wstring(total) + L" 个文件。");
            return 0;
        }

        case WM_DROPFILES: {
            HDROP hDrop = (HDROP)wParam;
            UINT n = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            std::vector<std::wstring> files;
            for (UINT i = 0; i < n; i++) {
                wchar_t buf[MAX_PATH] = L"";
                DragQueryFileW(hDrop, i, buf, MAX_PATH);
                if (DirExists(buf)) {
                    CollectFlac(buf, files);
                } else {
                    files.push_back(buf);
                }
            }
            DragFinish(hDrop);
            AddFiles(files);
            return 0;
        }

        case WM_DESTROY:
            g_cancel = true;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    g_hInst = hInst;
    SetProcessDPIAware();
    InitCommonControls();

    INITCOMMONCONTROLSEX icc = {sizeof(icc),
                                ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"FlacToWmaWindow";
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    g_hWnd = CreateWindowExW(0, L"FlacToWmaWindow", L"FLAC → WMA 转换器",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 840, 580,
                             nullptr, nullptr, hInst, nullptr);
    ShowWindow(g_hWnd, nCmdShow);
    UpdateWindow(g_hWnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int)m.wParam;
}

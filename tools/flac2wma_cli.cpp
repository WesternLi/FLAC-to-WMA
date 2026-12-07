// flac2wma_cli.cpp - 命令行版转换工具（用于测试 / 批处理）
//
// 用法：
//   flac2wma_cli.exe <输入.flac> [选项]
// 选项：
//   -o <目录>      输出目录（默认与源文件相同）
//   --no-tags      不写入标签
//   --no-cover     不写入封面
//   --overwrite    覆盖已存在的文件
#include <cstdio>
#include <clocale>
#include <string>

#include "../src/convert.h"
#include "../src/flac_meta.h"
#include "../src/pcm_decode.h"
#include "../src/util.h"

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setlocale(LC_ALL, ".UTF8");
    if (argc < 2) {
        wprintf(L"用法: flac2wma_cli.exe <输入.flac> [-o 目录] [--no-tags] [--no-cover] [--overwrite]\n");
        return 2;
    }

    std::wstring input;
    ConvertOptions opt;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"-o" && i + 1 < argc) {
            opt.outDir = argv[++i];
        } else if (a == L"--no-tags") {
            opt.writeTags = false;
        } else if (a == L"--no-cover") {
            opt.writeCover = false;
        } else if (a == L"--overwrite") {
            opt.overwrite = true;
        } else if (a == L"--allow-lossy") {
            opt.allowLossy = true;
        } else if (a[0] == L'-') {
            wprintf(L"未知选项: %s\n", a.c_str());
            return 2;
        } else {
            input = a;
        }
    }
    if (input.empty()) {
        wprintf(L"缺少输入文件\n");
        return 2;
    }

    // 显示 FLAC 元数据
    FlacInfo info;
    std::wstring err;
    if (FlacReadInfo(input, info, err)) {
        wprintf(L"源文件: %s\n", input.c_str());
        wprintf(L"  格式: %u Hz, %u 声道, %u 位, 时长 %.2f s\n", info.sampleRate, info.channels,
                info.bitsPerSample, info.DurationSec());
        for (const auto& t : info.tags) {
            wprintf(L"  标签 %s = %s\n", Utf8ToWide(t.first).c_str(), Utf8ToWide(t.second).c_str());
        }
        for (const auto& p : info.pictures) {
            wprintf(L"  封面: type=%u %s %u bytes (%s)\n", p.type, Utf8ToWide(p.mime).c_str(),
                    (unsigned)p.data.size(), Utf8ToWide(p.description).c_str());
        }
    }

    auto res = ConvertFlacToWma(input, opt, [](double frac) {
        if (frac >= 0) wprintf(L"\r转换中... %5.1f%%   ", frac * 100.0);
        return true;
    });
    wprintf(L"\n");

    if (!res.ok) {
        wprintf(L"转换失败: %s\n", res.error.c_str());
        fprintf(stderr, "FAIL: %s\n", WideToUtf8(res.error).c_str());
        fflush(stdout);
        return 1;
    }
    wprintf(L"完成: %s\n", res.outPath.c_str());
    wprintf(L"  编码: %s\n", res.codecName.c_str());
    wprintf(L"  大小: %s, 耗时: %.1f s\n", FormatSize(res.outBytes).c_str(), res.elapsedSec);
    if (!res.error.empty()) wprintf(L"  警告: %s\n", res.error.c_str());
    fprintf(stderr, "OK: %s\n", WideToUtf8(res.outPath).c_str());
    fflush(stdout);
    return 0;
}

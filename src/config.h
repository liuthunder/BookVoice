#pragma once

#include <windows.h>

#include <string>
#include <utility>
#include <vector>

namespace bv {

inline constexpr int kMaxRecent = 40;  // 最近阅读列表最多保留的条数

struct RecentEntry {
    std::wstring path;
    std::wstring title;
    int percent = 0;
};

struct SavedPosition {
    int chapter = 0;
    int block = 0;
    int scroll = -1;  // 全文连续滚动偏移（DIP，四舍五入）；-1 表示旧配置未记录
    bool valid = false;
};

// 配置与阅读进度持久化：%APPDATA%\BookVoice\config.ini（可用环境变量 BOOKVOICE_CONFIG_DIR 覆盖目录）。
class Config {
 public:
  void Load();
  bool Save() const;

  static std::wstring ConfigDir();
  static std::wstring ConfigFilePath();

  // [general]
  int fontSize = 20;
  std::wstring fontFamily = L"Microsoft YaHei";
  std::wstring voiceTokenId;
  int rate = 0;
  bool sidebarVisible = true;
  int marginX = 72;  // 正文左右留白（DIP）
  bool einkRefresh = true;  // 翻页时自动让墨水屏全屏刷新一次
  // 文本光栅化方式：0=ClearType（彩色屏旧行为），1=灰度抗锯齿（默认，墨水屏友好），
  // 2=灰度 + 强对比（笔画更黑，适合低灰阶/A2 快速刷新的墨水屏）。
  int inkMode = 1;
  int winX = 0;
  int winY = 0;
  int winW = 1180;
  int winH = 820;
  bool maximized = false;

  // [recent]
  std::vector<RecentEntry> recent;
  void AddRecent(const std::wstring& path, const std::wstring& title, int percent);
  void UpdateRecentPercent(const std::wstring& path, int percent);

  // [positions]
  SavedPosition GetPosition(const std::wstring& path) const;
  void SetPosition(const std::wstring& path, int chapter, int block, int scroll = -1);

 private:
  std::vector<std::pair<std::wstring, SavedPosition>> positions_;
};

}  // namespace bv
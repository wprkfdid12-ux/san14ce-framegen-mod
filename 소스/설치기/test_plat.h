// 리눅스 시험용 Plat — 진짜 파일(임시 폴더) + 가짜 깃허브(로컬 폴더) + 가짜 PC 정보
#pragma once
#include "app.h"
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <unistd.h>
#include <cerrno>

namespace fg {
struct TestPlat : Plat {
    std::string exe, gameDir, repoDir;        // repoDir = 가짜 깃허브 저장소 (updates/...)
    std::string running;                       // 켜진 게임 이름 (빈칸이면 꺼짐)
    int netMode = 0;                           // 0 정상, 1 연결 안 됨, 2 받다가 끊김, 3 내용 깨짐
    uint64_t fakeFree = 0;                     // 0 이면 진짜 값
    SysInfo si;
    std::string nowS = "2026-11-29 19:40:00";
    std::vector<std::string> httpLog;
    bool exists(const std::string &p) override { struct stat st; return stat(p.c_str(), &st) == 0; }
    bool readAll(const std::string &p, std::string &out, uint32_t &err) override {
        FILE *f = fopen(p.c_str(), "rb"); if (!f) { err = errno == EACCES ? 5 : 2; return false; }
        out.clear(); char b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n); fclose(f); return true; }
    bool writeAll(const std::string &p, const std::string &d, uint32_t &err) override {
        if (readonlyPrefix.size() && p.rfind(readonlyPrefix, 0) == 0) { err = 5; return false; }
        FILE *f = fopen(p.c_str(), "wb"); if (!f) { err = errno == EACCES ? 5 : 3; return false; }
        fwrite(d.data(), 1, d.size(), f); fclose(f); return true; }
    std::string readonlyPrefix, lockedFile;
    bool moveReplace(const std::string &a, const std::string &b, uint32_t &err) override { if (!lockedFile.empty() && (a == lockedFile || b == lockedFile)) { err = 32; return false; } if (rename(a.c_str(), b.c_str()) != 0) { err = 5; return false; } return true; }
    bool removeFile(const std::string &p, uint32_t &err) override { if (!lockedFile.empty() && p == lockedFile) { err = 32; return false; } if (unlink(p.c_str()) != 0) { err = errno == ENOENT ? 2 : 5; return errno == ENOENT; } return true; }
    void mkdirs(const std::string &p) override { std::string cur; for (size_t i = 0; i <= p.size(); i++) { if (i == p.size() || p[i] == '/') { if (!cur.empty()) mkdir(cur.c_str(), 0755); } if (i < p.size()) cur += p[i]; } }
    std::vector<std::string> list(const std::string &d) override { std::vector<std::string> v; DIR *dp = opendir(d.c_str()); if (!dp) return v; while (auto e = readdir(dp)) { std::string n = e->d_name; if (n == "." || n == "..") continue; v.push_back(n); } closedir(dp); return v; }
    int64_t mtime(const std::string &p) override { struct stat st; return stat(p.c_str(), &st) == 0 ? (int64_t)st.st_mtime : 0; }
    uint64_t freeSpace(const std::string &d) override { if (fakeFree) return fakeFree; struct statvfs s; return statvfs(d.c_str(), &s) == 0 ? (uint64_t)s.f_bavail * s.f_frsize : 0; }
    std::string errText(uint32_t e) override {
        switch (e) { case 2: return "지정된 파일을 찾을 수 없습니다."; case 3: return "지정된 경로를 찾을 수 없습니다."; case 5: return "액세스가 거부되었습니다.";
        case 32: return "다른 프로세스가 파일을 사용 중이기 때문에 프로세스가 액세스 할 수 없습니다."; case 12029: return "서버에 연결할 수 없습니다."; case 12002: return "작업 시간이 초과되었습니다."; }
        return "알 수 없는 오류"; }
    bool http(const std::string &url, std::string &out, HttpRes &r, std::function<void(uint64_t, uint64_t)> prog, std::atomic<bool> *cancel) override {
        httpLog.push_back(url);
        if (netMode == 1) { r.err = 12029; r.where = "연결"; return false; }
        std::string pre = "https://raw.githubusercontent.com/wprkfdid12-ux/";
        if (url.rfind(pre, 0) != 0) { r.status = 404; return true; }
        std::string rest = url.substr(pre.size()); size_t s = rest.find('/'); std::string repo = rest.substr(0, s);
        std::string path = rest.substr(s + 1 + strlen("main/"));
        if (repo != repoName) { r.status = 404; return true; }
        uint32_t e; if (!readAll(Join(repoDir, path), out, e)) { r.status = 404; out.clear(); return true; }
        if (netMode == 2 && out.size() > 100000) { r.got = out.size() / 3; out.clear(); r.err = 12002; r.where = "받는 중"; return false; }
        if (netMode == 3 && out.size() > 100000) out[out.size() / 2] ^= 0x5a;
        if (prog) { prog(out.size() / 2, out.size()); prog(out.size(), out.size()); }
        if (cancel && *cancel) return false;
        r.status = 200; r.got = out.size(); return true;
    }
    std::string repoName = "san14ce-framegen-mod";
    bool gameRunning(std::string &w) override { w = running; return !running.empty(); }
    SysInfo sysInfo() override { return si; }
    std::string findGame() override { return gameDir; }
    std::string now() override { return nowS; }
    std::string exePath() override { return exe; }
    std::string winVer() override { return "Windows 11 (빌드 26100)"; }
};
}  // namespace fg

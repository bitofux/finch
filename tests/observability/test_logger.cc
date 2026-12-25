/*
 * PROJECT : FINCH
 * FILE    : test_logger.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */
#include "../support/check.hpp"

#include <string>
#include <unistd.h>
#include <utility>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>

#include <finch/observability/logger.hpp>

using namespace finch::observability;

namespace {

// 捕获 stderr，创建 logger 后恢复进程 stderr
struct Capture final {
    int saved = -1;
    int read_fd = -1;
    int write_fd = -1;

    Capture() {
        int fds[2];
        CHECK(::pipe(fds) == 0);
        read_fd = fds[0];
        write_fd = fds[1];
        saved = ::dup(STDERR_FILENO);
        CHECK(saved >= 0);
        CHECK(::dup2(write_fd, STDERR_FILENO) >= 0);
    }

    void restore() {
        if (saved >= 0) {
            CHECK(::dup2(saved, STDERR_FILENO) >= 0);
            ::close(saved);
            saved = -1;
        }
        if (write_fd >= 0) {
            ::close(write_fd);
            write_fd = -1;
        }
    }

    std::string read_all() {
        restore();
        std::string out;
        char buffer[4096];
        for (;;) {
            const auto n = ::read(read_fd, buffer, sizeof(buffer));
            if (n <= 0) {
                break;
            }
            out.append(buffer, static_cast<std::size_t>(n));
        }
        ::close(read_fd);
        read_fd = -1;
        return out;
    }

    ~Capture() {
        restore();
        if (read_fd >= 0) {
            ::close(read_fd);
        }
    }
};

} // namespace

int main() {
    // 1. 正常写入固定字段，debug 被 info 级别过滤
    {
        Capture capture;
        auto created = Logger::create(Level::info);
        CHECK(created);
        auto logger = std::move(created).value();
        capture.restore();

        Record debug_record;
        debug_record.level = Level::debug;
        logger->write(debug_record);

        Record record;
        record.level = Level::info;
        record.module = Module::server;
        record.event = Event::server_started;
        record.code = Code::ok;
        record.reactor_id = 3;
        record.request_id = 7;
        record.index_version = 18446744073709551615ULL;
        logger->write(record);
        logger.reset();

        const auto text = capture.read_all();
        CHECK(text.find("\"schema_version\":1") != std::string::npos);
        CHECK(text.find("\"level\":\"info\"") != std::string::npos);
        CHECK(text.find("\"event\":\"server_started\"") != std::string::npos);
        CHECK(text.find("\"code\":\"ok\"") != std::string::npos);
        CHECK(text.find("\"reactor_id\":3") != std::string::npos);
        CHECK(text.find("\"request_id\":\"7\"") != std::string::npos);
        CHECK(text.find("\"index_version\":\"18446744073709551615\"") != std::string::npos);
        CHECK(text.find("\"cache_state\":null") != std::string::npos);
        CHECK(text.find("\"native_error\":0") != std::string::npos);
        CHECK(text.find("\"level\":\"debug\"") == std::string::npos);
    }

    // 2. off 不输出
    {
        Capture capture;
        auto created = Logger::create(Level::off);
        CHECK(created);
        auto logger = std::move(created).value();
        capture.restore();
        logger->write(Record{});
        logger.reset();
        CHECK(capture.read_all().empty());
    }

    // 3. 参数校验
    {
        CHECK(!Logger::create(Level::off, "x.log"));
        CHECK(!Logger::create(Level::info, {}, Rotation{100, 1}));
        CHECK(!Logger::create(Level::info, {}, Rotation{2048, 0}));
    }

    // 4. 写失败后置 failed，后续输出停用
    {
        int fds[2];
        CHECK(::pipe(fds) == 0);
        const auto saved = ::dup(STDERR_FILENO);
        CHECK(saved >= 0);
        CHECK(::dup2(fds[1], STDERR_FILENO) >= 0);
        auto created = Logger::create(Level::info);
        CHECK(created);
        auto logger = std::move(created).value();
        CHECK(::dup2(saved, STDERR_FILENO) >= 0);
        ::close(saved);
        ::close(fds[1]);
        ::close(fds[0]);

        logger->write(Record{});
        CHECK(logger->failed());
        CHECK(!logger->enabled(Level::info));
    }

    // 5. 文件输出：0600、按大小轮转、归档份数限制
    {
        char pattern[] = "/tmp/finch-log-XXXXXX";
        const char *root = ::mkdtemp(pattern);
        CHECK(root != nullptr);
        const std::string dir(root);
        const std::string path = dir + "/run.jsonl";
        {
            auto created = Logger::create(Level::info, path, Rotation{2048, 2});
            CHECK(created);
            auto logger = std::move(created).value();
            for (int i = 0; i < 30; ++i) {
                Record record;
                record.event = Event::query_finished;
                record.request_id = static_cast<std::uint64_t>(i);
                logger->write(record);
            }
            CHECK(!logger->failed());
        }

        struct stat info{};
        CHECK(::stat(path.c_str(), &info) == 0);
        CHECK(S_ISREG(info.st_mode));
        CHECK((info.st_mode & 0777) == 0600);
        CHECK(info.st_size <= 2048);
        struct stat archive1{}, archive2{}, archive3{};
        CHECK(::stat((dir + "/run.1.jsonl").c_str(), &archive1) == 0);
        CHECK(::stat((dir + "/run.2.jsonl").c_str(), &archive2) == 0);
        CHECK(::stat((dir + "/run.3.jsonl").c_str(), &archive3) != 0);

        // 已有当前文件族时拒绝再次创建
        CHECK(!Logger::create(Level::info, path, Rotation{2048, 2}));

        ::unlink(path.c_str());
        ::unlink((dir + "/run.1.jsonl").c_str());
        ::unlink((dir + "/run.2.jsonl").c_str());
        ::rmdir(dir.c_str());
    }

    // 6. 拒绝已有归档文件族
    {
        char pattern[] = "/tmp/finch-log-XXXXXX";
        const char *root = ::mkdtemp(pattern);
        CHECK(root != nullptr);
        const std::string dir(root);
        const std::string path = dir + "/run.jsonl";
        const int created =
            ::open((dir + "/run.1.jsonl").c_str(), O_CREAT | O_WRONLY | O_EXCL, 0600);
        CHECK(created >= 0);
        ::close(created);
        CHECK(!Logger::create(Level::info, path, Rotation{2048, 2}));
        ::unlink((dir + "/run.1.jsonl").c_str());
        ::rmdir(dir.c_str());
    }

    std::cout << "ok\n";
    return 0;
}

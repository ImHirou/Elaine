// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/save/files.hpp"

#include "base/log.hpp"
#include "base/platform.hpp"

namespace server {

std::string temporary_name(const std::string& path) { return path + "." + std::to_string(base::process_id()) + ".tmp"; }

struct Files::ReadJob {
    std::string path;
    void* ctx;
    u64 tag;
    Done done;
    std::vector<u8> bytes;
    bool found = false;
    std::string error;
};

struct Files::WriteJob {
    Files* files;
    std::string path;
    std::vector<u8> bytes;  // the job's own: `latest` may be replaced while this is out
    bool sync;
    std::string error;
};

void Files::read(const std::string& path, void* ctx, u64 tag, Done done) {
    if (const auto it = writing_.find(path); it != writing_.end()) {
        done(ctx, tag, it->second.latest, true);
        return;
    }
    if (UNLIKELY(!failed_.empty()))
        if (const auto it = failed_.find(path); it != failed_.end()) return done(ctx, tag, it->second, true);
    auto* job = new ReadJob{path, ctx, tag, done, {}, false, {}};
    ++jobs_;
    workers_.submit({&read_work, &read_done, this, job, 0, 0, 0, 0});
}

void Files::write(const std::string& path, std::span<const u8> bytes) {
    if (UNLIKELY(!writes_)) return;
    const auto [it, fresh] = writing_.try_emplace(path);
    Entry& e = it->second;
    e.latest.assign(bytes.begin(), bytes.end());
    ++asked_;
    if (fresh) {
        e.out = asked_;
        start_write(path, e);
    } else {
        if (!e.stale) e.next = asked_;
        e.stale = true;  // goes out when the write before it is back
    }
    if (UNLIKELY(!failed_.empty())) failed_.erase(path);
}

void Files::retry() {
    if (LIKELY(failed_.empty())) return;
    std::unordered_map<std::string, std::vector<u8>> again;
    again.swap(failed_);
    for (const auto& [path, bytes] : again) write(path, bytes);
}

void Files::start_write(const std::string& path, const Entry& e) {
    auto* job = new WriteJob{this, path, e.latest, sync_ || sync_all_, {}};
    ++jobs_;
    workers_.submit({&write_work, &write_done, this, job, 0, 0, 0, 0});
}

void Files::finish() {
    while (jobs_) workers_.drain();  // (a write that comes back may send the next one out)
}

void Files::read_work(base::Task& t) {
    auto* job = static_cast<ReadJob*>(t.data);
    const base::File fd = base::open_file(job->path.c_str(), base::kOpenRead);
    if (fd < 0) {
        if (!base::file_missing()) job->error = base::file_error();
        return;
    }
    const i64 size = base::file_size(fd);
    if (size < 0 || static_cast<usize>(size) > kMaxSize) {
        job->error = "not a file of this server";
        base::close_file(fd);
        return;
    }
    job->bytes.resize(static_cast<usize>(size));
    const bool whole = base::pread_all(fd, job->bytes.data(), job->bytes.size(), 0);
    base::close_file(fd);
    if (whole)
        job->found = true;
    else
        job->error = "short read";
}

void Files::read_done(base::Task& t) {
    auto* job = static_cast<ReadJob*>(t.data);
    Files& f = *static_cast<Files*>(t.ctx);
    --f.jobs_;
    if (!job->error.empty()) LOG_ERROR("cannot read %s: %s", job->path.c_str(), job->error.c_str());
    f.read_failed_ = !job->error.empty();
    job->done(job->ctx, job->tag, job->bytes, job->found);
    f.read_failed_ = false;
    delete job;
}

void Files::write_work(base::Task& t) {
    auto* job = static_cast<WriteJob*>(t.data);
    const std::string tmp = temporary_name(job->path);
    const base::File fd = base::open_file(tmp.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenTruncate);
    if (fd < 0) {
        job->error = base::file_error();
        return;
    }
    // (The text of what went wrong is taken where it went wrong: closing the file would lose it.)
    if (!base::pwrite_all(fd, job->bytes.data(), job->bytes.size(), 0) || (job->sync && !base::sync_file(fd)))
        job->error = base::file_error();
    base::close_file(fd);
    if (job->error.empty() && !base::replace_file(tmp.c_str(), job->path.c_str())) job->error = base::file_error();
    if (!job->error.empty()) base::remove_file(tmp.c_str());
}

void Files::write_done(base::Task& t) {
    auto* job = static_cast<WriteJob*>(t.data);
    Files& f = *job->files;
    --f.jobs_;
    const bool wrong = !job->error.empty();
    if (UNLIKELY(wrong)) {
        LOG_ERROR("cannot write %s: %s", job->path.c_str(), job->error.c_str());
        ++f.failures_;
    }
    const auto it = f.writing_.find(job->path);
    if (it != f.writing_.end()) {
        if (it->second.stale) {
            it->second.stale = false;
            it->second.out = it->second.next;
            f.start_write(it->first, it->second);
        } else {
            if (UNLIKELY(wrong)) f.failed_[job->path] = std::move(it->second.latest);
            f.writing_.erase(it);
        }
    }
    delete job;
}

bool file_there(const std::string& path, std::vector<u8>& bytes, usize most) {
    bytes.clear();
    const base::File file = base::open_file(path.c_str(), base::kOpenRead);
    if (file == base::kNoFile) return !base::file_missing();
    i64 size = base::file_size(file);
    if (size > 0 && static_cast<usize>(size) > most) size = 0;
    if (size > 0) bytes.resize(static_cast<usize>(size));
    if (size > 0 && !base::pread_all(file, bytes.data(), bytes.size(), 0)) bytes.clear();
    base::close_file(file);
    return true;
}

std::string unreadable_name(const std::string& path) {
    const auto there = [](const std::string& name) {
        const base::File f = base::open_file(name.c_str(), base::kOpenRead);
        if (f == base::kNoFile) return !base::file_missing();
        base::close_file(f);
        return true;
    };
    std::string aside = path + ".unreadable";
    for (u32 n = 2; there(aside); ++n) aside = path + ".unreadable-" + std::to_string(n);
    return aside;
}

void set_aside(const std::string& path, const char* then, bool writes) {
    if (!writes) {
        LOG_ERROR("%s is not a file this server reads: %s", path.c_str(), then);
        return;
    }
    const std::string aside = unreadable_name(path);
    if (base::replace_file(path.c_str(), aside.c_str()))
        LOG_ERROR("%s is not a file this server reads: it is %s now, and %s", path.c_str(), aside.c_str(), then);
    else
        LOG_ERROR("%s is not a file this server reads, and cannot be moved aside (%s): %s", path.c_str(),
                  base::file_error().c_str(), then);
}

}  // namespace server

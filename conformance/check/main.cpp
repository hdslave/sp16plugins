// SPDX-License-Identifier: MIT
//
// sp16plugins-check: checks a .clap against the sp16plugins standard (SPEC.md).
//
//   sp16plugins-check [--unit] [options] <file.clap>
//   sp16plugins-check --zip <release.zip>
//
// Each group of checks runs in its own child process, which loads the library, calls clap_entry.init once, runs the
// group and calls deinit: a plug-in that crashes, hangs or exits fails that group and the others still run.
#include "check.h"
#include "elf_check.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <poll.h>
#include <set>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

using namespace sp16plugins::check;

namespace
{
const char* const kVersion = "0.2.0";

struct Options
{
    std::string path, zip;
    bool unit = false, elfOnly = false, fork = true, verbose = false, quiet = false;
    std::set<std::string> plugins, groups;
    int jobs = 1;
    int timeout = 600;
    bool expect = false;
    std::set<std::string> expected, expectedWarnings;
};

struct Group
{
    const char* name;
    const char* section; // for a crash or a hang
    void (*run)(Session&, const std::string&);
};
const Group kGroups[] = {{"basics", "3", groupBasics},       {"blocks", "3.2", groupBlocks},
                         {"notes", "4", groupNotes},         {"transport", "5", groupTransport},
                         {"state", "7", groupState},         {"presets", "8.1", groupPresets},
                         {"screen", "9", groupScreen},       {"sleep", "11", groupSleep}};

struct Line
{
    std::vector<std::string> f;
};

std::vector<Line> parse(const std::string& text)
{
    std::vector<Line> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
    {
        Line l;
        std::size_t start = 0;
        for (std::size_t i = 0; i <= line.size(); ++i)
            if (i == line.size() || line[i] == '\t')
            {
                l.f.push_back(line.substr(start, i - start));
                start = i + 1;
            }
        if (! l.f.empty())
            out.push_back(l);
    }
    return out;
}

std::string join(const std::vector<std::string>& lines)
{
    std::string s;
    for (const auto& l : lines)
        s += l + "\n";
    return s;
}

// One job: discovery (group == nullptr) or one group for one plug-in.
struct Job
{
    const Group* group = nullptr;
    std::string plugin;
    std::string output;
    std::string crash; // set when the child died or hung
};

void runInSession(Session& s, const Job& job)
{
    try
    {
        if (! job.group)
            groupDiscover(s);
        else
            job.group->run(s, job.plugin);
    }
    catch (const std::exception& e)
    {
        s.out.result(Status::Fail, job.group ? job.group->section : "1", job.plugin,
                     std::string("checker error: ") + e.what());
    }
}

// The child reports 'G' when its checks are done and 'E' when the library is closed; the parent takes a missing
// marker as a crash, so a plug-in that calls exit() does not leave half a group passing.
int childMain(const Options& o, const Job& job, int fd)
{
    Reporter rep(fd);
    Session s(o.path, rep, o.verbose);
    if (s.open())
        runInSession(s, job);
    rep.marker('G');
    s.finish();
    rep.marker('E');
    return 0;
}

std::string signalName(int sig)
{
    const char* n = strsignal(sig);
    return fmt("signal %d, %s", sig, n ? n : "?");
}

// Runs the jobs in child processes, `parallel` at a time.
void runForked(const Options& o, std::vector<Job>& jobs)
{
    struct Running
    {
        pid_t pid;
        int fd;
        std::size_t job;
        std::chrono::steady_clock::time_point start;
    };
    std::vector<Running> running;
    std::size_t next = 0;
    std::fflush(stdout);
    std::fflush(stderr);
    while (next < jobs.size() || ! running.empty())
    {
        while (next < jobs.size() && static_cast<int>(running.size()) < std::max(1, o.jobs))
        {
            int fds[2];
            if (pipe(fds) != 0)
            {
                jobs[next++].crash = "cannot make a pipe";
                continue;
            }
            const pid_t pid = fork();
            if (pid == 0)
            {
                close(fds[0]);
                dup2(2, 1); // the plug-in's own prints go to stderr, the report stays on stdout
                _exit(childMain(o, jobs[next], fds[1]));
            }
            close(fds[1]);
            if (pid < 0)
            {
                close(fds[0]);
                jobs[next++].crash = "cannot fork";
                continue;
            }
            running.push_back({pid, fds[0], next++, std::chrono::steady_clock::now()});
        }
        std::vector<pollfd> polls;
        for (const auto& r : running)
            polls.push_back({r.fd, POLLIN, 0});
        poll(polls.data(), polls.size(), 200);
        for (std::size_t i = 0; i < running.size();)
        {
            auto& r = running[i];
            bool eof = false;
            if (polls[i].revents & (POLLIN | POLLHUP | POLLERR))
            {
                char buf[4096];
                const ssize_t n = read(r.fd, buf, sizeof buf);
                if (n > 0)
                    jobs[r.job].output.append(buf, static_cast<std::size_t>(n));
                else
                    eof = true;
            }
            const auto age = std::chrono::steady_clock::now() - r.start;
            if (! eof && age > std::chrono::seconds(o.timeout))
            {
                kill(r.pid, SIGKILL);
                jobs[r.job].crash = fmt("did not finish within %d s (killed)", o.timeout);
                eof = true;
            }
            if (! eof)
            {
                ++i;
                continue;
            }
            close(r.fd);
            int status = 0;
            waitpid(r.pid, &status, 0);
            if (jobs[r.job].crash.empty())
            {
                if (WIFSIGNALED(status))
                    jobs[r.job].crash = "the plug-in crashed (" + signalName(WTERMSIG(status)) + ")";
                else if (WIFEXITED(status) && WEXITSTATUS(status) != 0)
                    jobs[r.job].crash = fmt("the check process exited with status %d", WEXITSTATUS(status));
            }
            polls.erase(polls.begin() + static_cast<long>(i));
            running.erase(running.begin() + static_cast<long>(i));
        }
    }
}

int usage()
{
    std::fprintf(stderr,
                 "usage: sp16plugins-check [options] <file.clap>\n"
                 "       sp16plugins-check --zip <release.zip>\n"
                 "  --zip FILE             check a release ZIP's layout (SPEC 2.5)\n"
                 "  --unit                 also check the binary for the unit (SPEC 1.2, 1.3)\n"
                 "  --elf-only             only the binary checks (implies --unit), for a host that cannot load the file\n"
                 "  --plugin ID            check only this plug-in (repeatable)\n"
                 "  --only G1,G2           only these groups: basics blocks notes transport state presets screen sleep\n"
                 "  -j N                   run N check processes at once (default 1)\n"
                 "  --timeout SECONDS      per check process (default 600)\n"
                 "  --no-fork              run everything in this process (a crash ends the run)\n"
                 "  --expect-fail S1,S2    succeed only if exactly these SPEC sections fail (the kit's self-tests)\n"
                 "  --expect-warn S1,S2    and only if at least these sections have warnings\n"
                 "  --verbose              print the plug-in's log; --quiet: print only FAIL and WARN lines\n");
    return 2;
}

std::set<std::string> splitList(const std::string& s)
{
    std::set<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == ',')
        {
            if (i > start)
                out.insert(s.substr(start, i - start));
            start = i + 1;
        }
    return out;
}

struct Printed
{
    int pass = 0, fail = 0, warn = 0, skip = 0, info = 0;
    std::set<std::string> failing, warned;
};

void printResult(const Options& o, Printed& p, const std::string& status, const std::string& section,
                 const std::string& message)
{
    if (status == "PASS")
        ++p.pass;
    else if (status == "FAIL")
    {
        ++p.fail;
        p.failing.insert(section);
    }
    else if (status == "WARN")
    {
        ++p.warn;
        p.warned.insert(section);
    }
    else if (status == "SKIP")
        ++p.skip;
    else
        ++p.info;
    if (o.quiet && status != "FAIL" && status != "WARN")
        return;
    std::printf("  %-4s  %-5s %s\n", status.c_str(), section.c_str(), message.c_str());
}
} // namespace

int main(int argc, char** argv)
{
    Options o;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--unit")
            o.unit = true;
        else if (a == "--elf-only")
            o.unit = o.elfOnly = true;
        else if (a == "--plugin")
            o.plugins.insert(value());
        else if (a == "--zip")
            o.zip = value();
        else if (a == "--only")
            o.groups = splitList(value());
        else if (a == "-j")
            o.jobs = std::atoi(value().c_str());
        else if (a.size() > 2 && a.compare(0, 2, "-j") == 0)
            o.jobs = std::atoi(a.c_str() + 2);
        else if (a == "--timeout")
            o.timeout = std::atoi(value().c_str());
        else if (a == "--no-fork")
            o.fork = false;
        else if (a == "--expect-fail")
        {
            o.expect = true;
            o.expected = splitList(value());
        }
        else if (a == "--expect-warn")
        {
            o.expect = true;
            o.expectedWarnings = splitList(value());
        }
        else if (a == "--verbose")
            o.verbose = true;
        else if (a == "--quiet")
            o.quiet = true;
        else if (a == "-h" || a == "--help")
            return usage();
        else if (! a.empty() && a[0] == '-')
        {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return usage();
        }
        else if (o.path.empty())
            o.path = a;
        else
            return usage();
    }
    if ((o.path.empty() && o.zip.empty()) || o.timeout <= 0)
        return usage();
    for (const auto& g : o.groups)
        if (std::none_of(std::begin(kGroups), std::end(kGroups), [&](const Group& k) { return g == k.name; }))
        {
            std::fprintf(stderr, "unknown group %s\n", g.c_str());
            return usage();
        }

    std::printf("sp16plugins-check %s (sp16plugins standard 0.2)\n", kVersion);
    Printed printed;
    if (! o.zip.empty())
    {
        std::printf("\nrelease ZIP %s (SPEC 2.5)\n", o.zip.c_str());
        for (const auto& f : checkReleaseZip(o.zip))
            printResult(o, printed, f.status, f.section, f.message);
    }
    if (! o.path.empty())
        std::printf("\nfile: %s\n", o.path.c_str());
    ElfReport elf;
    if (o.unit && ! o.path.empty())
    {
        elf = checkUnitBinary(o.path);
        std::printf("\nbinary for the unit (SPEC 1.2, 1.3)\n");
        for (const auto& f : elf.findings)
            printResult(o, printed, f.status, f.section, f.message);
    }

    std::vector<PluginEntry> plugins;
    std::vector<Job> jobs;
    std::map<std::string, std::pair<std::string, std::string>> hostViolations; // key -> (section, text)
    std::map<std::string, uint32_t> hostCounts;
    std::vector<std::pair<std::string, std::vector<Line>>> sections; // header -> result lines

    auto collect = [&](const Job& job, const std::string& output) {
        std::vector<Line> results;
        std::string stage;
        bool checked = false, closed = false;
        for (const auto& l : parse(output))
        {
            if (l.f[0] == "S" && l.f.size() >= 2)
                stage = l.f[1];
            else if (l.f[0] == "M" && l.f.size() >= 2)
            {
                checked = checked || l.f[1] == "G";
                closed = closed || l.f[1] == "E";
            }
            if (l.f[0] == "P" && l.f.size() >= 4 && ! job.group)
                plugins.push_back({l.f[1], l.f[2], l.f[3]});
            else if (l.f[0] == "R" && l.f.size() >= 5)
                results.push_back(l);
            else if (l.f[0] == "H" && l.f.size() >= 6)
            {
                const std::string key = l.f[1] + "|" + l.f[2] + "|" + l.f[3];
                hostViolations[key] = {l.f[1], (l.f[3].empty() ? "" : l.f[3] + ": ") + l.f[5]};
                hostCounts[key] += static_cast<uint32_t>(std::strtoul(l.f[4].c_str(), nullptr, 10));
            }
        }
        if (o.fork && (! closed || ! job.crash.empty()))
        {
            const std::string what = job.crash.empty() ? "the check process ended early (exit status 0: did the plug-in "
                                                         "call exit?)"
                                                       : job.crash;
            const std::string checks = job.group ? std::string("the ") + job.group->name + " checks" : "loading";
            Line l;
            if (! checked) // during the checks: the section being checked
                l.f = {"R", "FAIL", ! stage.empty() ? stage : job.group ? job.group->section : "1.1", job.plugin,
                       what + " during " + checks};
            else // after them: clap_entry.deinit, the library's unloading
                l.f = {"R", "FAIL", "10.1", job.plugin,
                       what + " in clap_entry.deinit or while the library was unloaded, after " + checks};
            results.push_back(l);
        }
        return results;
    };

    if (! o.elfOnly && ! o.path.empty())
    {
        // Discovery first: which plug-ins the file has.
        std::unique_ptr<Reporter> sharedRep;
        std::unique_ptr<Session> shared;
        Job discover;
        if (o.fork)
        {
            std::vector<Job> one(1);
            runForked(o, one);
            discover = one[0];
        }
        else
        {
            sharedRep = std::make_unique<Reporter>();
            shared = std::make_unique<Session>(o.path, *sharedRep, o.verbose);
            if (shared->open())
                runInSession(*shared, discover);
            discover.output = join(sharedRep->lines);
            sharedRep->lines.clear();
        }
        sections.push_back({"library", collect(discover, discover.output)});
        for (const auto& want : o.plugins)
            if (std::none_of(plugins.begin(), plugins.end(), [&](const PluginEntry& p) { return p.id == want; }))
            {
                Line l;
                l.f = {"R", "FAIL", "1.1", want, "the file has no plug-in with this id (--plugin)"};
                sections.front().second.push_back(l);
            }
        for (const auto& p : plugins)
        {
            if (! o.plugins.empty() && ! o.plugins.count(p.id))
                continue;
            for (const auto& g : kGroups)
                if (o.groups.empty() || o.groups.count(g.name))
                {
                    Job j;
                    j.group = &g;
                    j.plugin = p.id;
                    jobs.push_back(j);
                }
        }
        if (o.fork)
            runForked(o, jobs);
        else if (shared)
        {
            for (auto& j : jobs)
            {
                if (shared->lib.initialized())
                    runInSession(*shared, j);
                j.output = join(sharedRep->lines);
                sharedRep->lines.clear();
            }
            shared->finish();
            discover.output = join(sharedRep->lines); // the host self-test lines
            sections.front().second = [&] {
                auto lines = sections.front().second;
                for (const auto& l : collect(Job{}, discover.output))
                    lines.push_back(l);
                return lines;
            }();
        }
        for (const auto& p : plugins)
        {
            std::vector<Line> lines;
            for (const auto& j : jobs)
                if (j.plugin == p.id)
                    for (const auto& l : collect(j, j.output))
                        lines.push_back(l);
            if (! lines.empty() || o.plugins.empty() || o.plugins.count(p.id))
                sections.push_back({"plug-in " + p.id + " \"" + p.name + "\" (" + p.kind + ")", lines});
        }
    }

    // SPEC 1.2 with the file's ids known: only the conformance plug-in may also export its report function.
    if (o.unit && elf.elf && (elf.entry || ! elf.exports.empty())) // without clap_entry the 1.2 FAIL is above
    {
        const bool conformanceIds = ! plugins.empty() && std::all_of(plugins.begin(), plugins.end(), [](const PluginEntry& p) {
            return p.id.rfind(SP16PLUGINS_CONFORMANCE_ID_PREFIX, 0) == 0;
        });
        std::vector<std::string> extra;
        bool reportOnly = true;
        for (const auto& e : elf.exports)
            if (e != SP16PLUGINS_CONFORMANCE_REPORT_SYMBOL)
                extra.push_back(e), reportOnly = false;
        std::string list;
        for (std::size_t i = 0; i < elf.exports.size() && i < 8; ++i)
            list += (i ? ", " : "") + elf.exports[i];
        if (elf.exports.size() > 8)
            list += fmt(", ... (%zu in all)", elf.exports.size());
        std::printf("\nexported symbols (SPEC 1.2)\n");
        if (elf.exports.empty() && elf.entry)
            printResult(o, printed, "PASS", "1.2", "exports exactly one symbol, clap_entry");
        else if (reportOnly && conformanceIds)
            printResult(o, printed, "PASS", "1.2",
                        "exports clap_entry and the conformance plug-in's test-only sp16plugins_conformance_report "
                        "(allowed only for org.sp16plugins.conformance.* files)");
        else if (reportOnly && o.elfOnly)
            printResult(o, printed, "WARN", "1.2",
                        "exports sp16plugins_conformance_report, allowed only in the conformance plug-in (--elf-only cannot "
                        "read the ids)");
        else
            printResult(o, printed, "FAIL", "1.2",
                        fmt("exports %zu symbol(s) other than clap_entry: %s", elf.exports.size(), list.c_str()));
    }

    for (const auto& [header, lines] : sections)
    {
        std::printf("\n%s\n", header.c_str());
        if (lines.empty())
            std::printf("  (no results)\n");
        for (const auto& l : lines)
            printResult(o, printed, l.f[1], l.f[2], (header == "library" && ! l.f[3].empty() ? l.f[3] + ": " : "") + l.f[4]);
    }

    if (! o.elfOnly && ! o.path.empty())
    {
        std::printf("\nhost self-test (the conformance plug-in's own report)\n");
        bool any = false;
        for (const auto& j : jobs)
            any = any || ! j.output.empty();
        if (hostViolations.empty())
            std::printf("  %s\n", any ? "no host violations reported (or the file is not the conformance plug-in)" : "-");
        for (const auto& [key, v] : hostViolations)
            std::printf("  FAIL  %-5s the checker broke the SPEC as a host: %s (%ux)\n", v.first.c_str(),
                        v.second.c_str(), hostCounts[key]);
    }

    std::string failing;
    for (const auto& f : printed.failing)
        failing += (failing.empty() ? "" : ", ") + f;
    std::printf("\nsummary: %d passed, %d failed, %d warnings, %d skipped, %d notes; failing sections: %s\n",
                printed.pass, printed.fail, printed.warn, printed.skip, printed.info,
                failing.empty() ? "none" : failing.c_str());
    if (! hostViolations.empty())
        std::printf("the checker itself broke the SPEC %zu way(s) as a host (see above)\n", hostViolations.size());
    if (o.expect)
    {
        bool warned = true;
        for (const auto& w : o.expectedWarnings)
            warned = warned && printed.warned.count(w);
        const bool ok = printed.failing == o.expected && warned && hostViolations.empty();
        std::string want, warn;
        for (const auto& f : o.expected)
            want += (want.empty() ? "" : ", ") + f;
        for (const auto& f : o.expectedWarnings)
            warn += (warn.empty() ? "" : ", ") + f;
        std::printf("expected failing sections: %s; expected warnings in: %s -> %s\n", want.empty() ? "none" : want.c_str(),
                    warn.empty() ? "-" : warn.c_str(), ok ? "as expected" : "NOT as expected");
        return ok ? 0 : 1;
    }
    return printed.fail || ! hostViolations.empty() ? 1 : 0;
}

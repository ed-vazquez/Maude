// This file is part of Maude. Distributed under GPL version 2 or later.
// Optional, offline collector calibration. Included only by main.cc.
#ifndef MAUDE_GC_PROFILE_HH
#define MAUDE_GC_PROFILE_HH

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace GCProfile
{
  struct Setting
  {
    int kib, arenas;
  };

  static void
  require(bool ok, const string& reason)
  {
    if (!ok)
      {
        cerr << "GC profile error: " << reason << endl;
        exit(EXIT_FAILURE);
      }
  }

  static string
  header()
  {
    struct utsname u;
    require(uname(&u) == 0, "cannot identify host");
    return string("MaudeGC/1 ") + PACKAGE_VERSION + " " + u.sysname + " " +
      u.machine + " " + u.nodename;
  }

  static string
  record(Setting s)
  {
    return header() + "\n" + to_string(s.kib) + " " + to_string(s.arenas) + "\n";
  }

  static Setting
  load(const string& path)
  {
    struct stat st;
    require(lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 1024,
            "expected a small regular profile file at " + path);
    ifstream in(path);
    string first;
    Setting s = {};
    require(getline(in, first) && first == header() && (in >> s.kib >> s.arenas) &&
            s.kib >= 1 && s.kib <= 1048576 && s.arenas >= 0 && s.arenas <= 1024,
            "invalid settings or incompatible host/version at " + path);
    in.seekg(0);
    string expected = record(s);
    char buf[1024];
    in.read(buf, sizeof buf);
    require(in.eof() && !in.bad() && string(buf, in.gcount()) == expected,
            "malformed profile at " + path);
    return s;
  }

  static void
  save(const string& path, Setting s)
  {
    string tmp = path + ".XXXXXX";
    int fd = mkstemp(&tmp[0]);
    require(fd >= 0, "cannot create profile beside " + path);
    string text = record(s);
    bool ok = write(fd, text.data(), text.size()) == ssize_t(text.size()) && fsync(fd) == 0;
    if (close(fd) != 0 || !ok || rename(tmp.c_str(), path.c_str()) != 0)
      {
        unlink(tmp.c_str());
        require(false, "could not save " + path);
      }
  }

  struct Trial
  {
    Setting s;
    double ms[3];
    long peakKiB;
  };

  static bool
  identical(FILE* a, FILE* b)
  {
    rewind(a);
    rewind(b);
    char x[8192], y[8192];
    for (;;)
      {
        size_t n = fread(x, 1, sizeof x, a);
        if (n != fread(y, 1, sizeof y, b) || memcmp(x, y, n))
          return false;
        if (n < sizeof x)
          return feof(a) && feof(b) && !ferror(a) && !ferror(b);
      }
  }

  static void
  measure(const char* exe, FILE* input, FILE* reference, Trial& trial, int round, bool first)
  {
    FILE* out = first ? reference : tmpfile();
    FILE* err = tmpfile();
    require(out && err, "cannot create trial files");
    rewind(input);
    string k = "-gc-initial-kib=" + to_string(trial.s.kib);
    string a = "-gc-min-arenas=" + to_string(trial.s.arenas);
    auto start = chrono::steady_clock::now();
    pid_t child = fork();
    require(child >= 0, "cannot start trial");
    if (child == 0)
      {
        if (dup2(fileno(input), STDIN_FILENO) < 0 ||
            dup2(fileno(out), STDOUT_FILENO) < 0 ||
            dup2(fileno(err), STDERR_FILENO) < 0)
          _exit(126);
        execlp(exe, exe, "-no-banner", "-no-advise", "-no-wrap", "-no-ansi-color",
               k.c_str(), a.c_str(), static_cast<char*>(nullptr));
        _exit(127);
      }
    struct rusage usage;
    int status;
    pid_t done;
    do
      done = wait4(child, &status, 0, &usage);
    while (done < 0 && errno == EINTR);
    trial.ms[round] = chrono::duration<double, milli>(chrono::steady_clock::now() - start).count();
    require(done == child && WIFEXITED(status) && WEXITSTATUS(status) == 0, "trial failed");
    long rss = usage.ru_maxrss;
#ifdef __APPLE__
    rss /= 1024;
#endif
    trial.peakKiB = max(trial.peakKiB, rss);
    rewind(err);
    int ch = fgetc(err);
    if (ch != EOF)
      {
        for (int i = 0; i < 512 && ch != EOF; ++i, ch = fgetc(err))
          cerr << char(ch);
        require(false, "trial emitted diagnostics");
      }
    require(!ferror(err), "cannot read trial diagnostics");
    fclose(err);
    if (first)
      {
        rewind(out);
        char line[256];
        bool ran = false;
        while (fgets(line, sizeof line, out))
          if (strncmp(line, "rewrites: ", 10) == 0 || strncmp(line, "states: ", 8) == 0)
            ran = true;
        require(ran && !ferror(out), "use a batch workload with visible rewrite or search statistics");
      }
    else
      {
        require(identical(reference, out), "output differs from the default trial");
        fclose(out);
      }
  }

  static void
  tune(const char* exe, const string& path, const char* workload)
  {
    struct stat st, model;
    require(stat(workload, &model) == 0 && S_ISREG(model.st_mode), "expected a regular workload file");
    if (lstat(path.c_str(), &st) == 0)
      {
        require(st.st_dev != model.st_dev || st.st_ino != model.st_ino, "profile is the input");
        load(path);  // Never overwrite an unrelated file.
      }
    else
      require(errno == ENOENT, "cannot inspect profile path");
    FILE* input = tmpfile();
    FILE* reference = tmpfile();
    FILE* src = fopen(workload, "rb");
    require(input && reference && src, "cannot open workload or temporary files");
    require(fputs("set show timing off .\n", input) >= 0, "cannot prepare batch");
    char buf[8192];
    while (size_t n = fread(buf, 1, sizeof buf, src))
      require(fwrite(buf, 1, n, input) == n, "cannot stage workload");
    require(!ferror(src) && fflush(input) == 0, "cannot read or stage workload");
    fclose(src);

    const Setting grid[] = {{220,0}, {8192,0}, {65536,0}, {8192,64}, {65536,64},
                            {8192,256}, {65536,256}, {8192,512}, {65536,512}};
    const int count = sizeof grid / sizeof grid[0];
    Trial trials[count] = {};
    for (int i = 0; i < count; ++i)
      trials[i].s = grid[i];
    // Rotate trial order between rounds. Compare every result with the first baseline.
    for (int round = 0; round < 3; ++round)
      for (int j = 0; j < count; ++j)
        measure(exe, input, reference, trials[(j + 4 * round) % count], round, !round && !j);
    fclose(input);
    fclose(reference);

    double fastest = trials[0].ms[0];
    for (Trial& t : trials)
      {
        sort(t.ms, t.ms + 3);
        fastest = min(fastest, t.ms[1]);
        cerr << "GC candidate " << t.s.kib << " KiB, " << t.s.arenas << " arenas, "
             << t.ms[1] << " ms median, " << t.peakKiB << " KiB peak RSS\n";
      }
    const Trial* best = nullptr;
    for (const Trial& t : trials)
      if (t.ms[1] <= fastest * 1.03 && (!best || t.peakKiB < best->peakKiB ||
          (t.peakKiB == best->peakKiB && t.ms[1] < best->ms[1])))
        best = &t;
    save(path, best->s);
    cerr << "GC profile saved to " << path << " (" << best->s.kib << " KiB, "
         << best->s.arenas << " arenas)\n";
  }

  static void
  startup(int argc, char** argv)
  {
    const char* path = nullptr;
    const char* workload = nullptr;
    bool tuning = false, manual = false, quiet = false;
    for (int i = 1; i < argc; ++i)
      {
        const char* arg = argv[i];
        if (strncmp(arg, "-gc-tune", 8) == 0 || strncmp(arg, "-gc-profile", 11) == 0)
          {
            require(!path, "specify one profile option");
            tuning = arg[4] == 't';
            const char* eq = arg + (tuning ? 8 : 11);
            require(*eq == '=' && eq[1], "missing =PATH");
            path = eq + 1;
          }
        else if (strcmp(arg, "-no-advise") == 0)
          quiet = true;
        else if (*arg != '-')
          workload = arg;
        else if (strncmp(arg, "-gc-", 4) == 0)
          manual = true;
      }
    if (!path)
      return;
    require(!manual, "cannot combine profile and manual GC options");
    if (tuning)
      {
        require(argc == 3 && workload, "usage: maude -gc-tune=PATH workload.maude");
        tune(argv[0], path, workload);
        exit(EXIT_SUCCESS);
      }
    Setting s = load(path);
    MemoryCell::setInitialTargetKiB(s.kib);
    MemoryCell::setMinimumArenas(s.arenas);
    if (!quiet)
      cerr << "GC profile loaded from " << path << " (" << s.kib << " KiB, "
           << s.arenas << " arenas)\n";
  }
}
#endif

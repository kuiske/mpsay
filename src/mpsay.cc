// mpsay: speak text to a WAV file with the Linux build of Mikropuhe (mikropuhed), without
// PulseAudio, the FIFO or the daemon. The unmodified mikropuhed executable is loaded as a
// library (from an in-memory copy with its PIE flag cleared, which glibc requires for
// dlopen), and its own MikropuheClient is driven with a callback that collects the audio.
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <ftw.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <climits>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

bool verbose = false;

std::vector<char> read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + path);
    return std::vector<char>(std::istreambuf_iterator<char>(f), {});
}

// Clear DF_1_PIE in DT_FLAGS_1 so that glibc agrees to dlopen() the executable.
void clear_pie_flag(std::vector<char> &elf) {
    auto *eh = reinterpret_cast<Elf64_Ehdr *>(elf.data());
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) || eh->e_ident[EI_CLASS] != ELFCLASS64 || eh->e_machine != EM_X86_64)
        throw std::runtime_error("not an x86_64 ELF file");
    auto *ph = reinterpret_cast<Elf64_Phdr *>(elf.data() + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_DYNAMIC) continue;
        for (auto *d = reinterpret_cast<Elf64_Dyn *>(elf.data() + ph[i].p_offset); d->d_tag != DT_NULL; d++)
            if (d->d_tag == DT_FLAGS_1) d->d_un.d_val &= ~(Elf64_Xword)DF_1_PIE;
    }
}

// Symbol values from the (non-dynamic) .symtab of the file.
uint64_t find_symbol(const std::vector<char> &elf, const char *name) {
    auto *eh = reinterpret_cast<const Elf64_Ehdr *>(elf.data());
    auto *sh = reinterpret_cast<const Elf64_Shdr *>(elf.data() + eh->e_shoff);
    for (int i = 0; i < eh->e_shnum; i++) {
        if (sh[i].sh_type != SHT_SYMTAB) continue;
        auto *syms = reinterpret_cast<const Elf64_Sym *>(elf.data() + sh[i].sh_offset);
        const char *strtab = elf.data() + sh[sh[i].sh_link].sh_offset;
        for (size_t k = 0; k < sh[i].sh_size / sizeof(Elf64_Sym); k++)
            if (!strcmp(strtab + syms[k].st_name, name)) return syms[k].st_value;
    }
    throw std::runtime_error(std::string("symbol not found: ") + name);
}

// UTF-8 -> Windows-1252 (the engine's text encoding). Unmappable characters become spaces.
std::string utf8_to_cp1252(const std::string &s) {
    static const uint16_t hi[32] = {0x20ac, 0x81, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
                                    0x2039, 0x0152, 0x8d, 0x017d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
                                    0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d, 0x017e, 0x0178};
    std::string out;
    for (size_t i = 0; i < s.size();) {
        uint32_t c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (n > 1) {
            c &= 0x3f >> (n - 1);
            for (int k = 1; k < n && i + k < s.size(); k++) c = c << 6 | ((unsigned char)s[i + k] & 0x3f);
        }
        i += n;
        if (c < 0x80 || (c >= 0xa0 && c < 0x100)) { out += (char)c; continue; }
        int m = -1;
        for (int k = 0; k < 32; k++) if (hi[k] == c) m = 0x80 + k;
        out += m >= 0 ? (char)m : ' ';
    }
    return out;
}

std::vector<int16_t> samples;

int collect_audio(short *buf, int n, void *) {
    samples.insert(samples.end(), buf, buf + n);
    return 0;
}

void write_wav(const std::string &path, const std::vector<int16_t> &pcm, int rate) {
    FILE *f = path == "-" ? stdout : fopen(path.c_str(), "wb");
    if (!f) throw std::runtime_error("cannot write " + path + ": " + strerror(errno));
    uint32_t data = pcm.size() * 2, riff = 36 + data, fmt = 16, sr = rate, br = rate * 2;
    uint16_t pcmfmt = 1, ch = 1, align = 2, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcmfmt, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fwrite(pcm.data(), 2, pcm.size(), f);
    bool failed = ferror(f) || fflush(f) != 0;
    if (f != stdout && fclose(f) != 0) failed = true;
    if (failed) throw std::runtime_error("error writing " + path);
}

int list_voices(const std::string &resdir) {
    DIR *d = opendir(resdir.c_str());
    if (!d) { fprintf(stderr, "cannot open %s: %s\n", resdir.c_str(), strerror(errno)); return 1; }
    std::vector<std::string> names;
    while (dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".pu5") == 0) names.push_back(n.substr(0, n.size() - 4));
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (auto &n : names) puts(n.c_str());
    return 0;
}

// Give the engine a private $HOME whose .mikropuhe/res is the resource directory.
std::string make_home(const std::string &resdir) {
    const char *tmp = getenv("TMPDIR");
    std::string pattern = std::string(tmp ? tmp : "/tmp") + "/mpsay.XXXXXX";
    std::vector<char> buf(pattern.begin(), pattern.end());
    buf.push_back(0);
    if (!mkdtemp(buf.data())) throw std::runtime_error("mkdtemp failed");
    std::string home = buf.data();
    if (mkdir((home + "/.mikropuhe").c_str(), 0700) != 0) throw std::runtime_error("mkdir failed");
    char abspath[PATH_MAX];
    if (!realpath(resdir.c_str(), abspath)) throw std::runtime_error("no resource directory " + resdir);
    if (symlink(abspath, (home + "/.mikropuhe/res").c_str()) != 0) throw std::runtime_error("symlink failed");
    return home;
}

// Remove the private $HOME: depth first, never following symlinks (res stays untouched).
int remove_entry(const char *path, const struct stat *st, int type, struct FTW *) {
    if (verbose && type == FTW_F) {
        std::ifstream in(path);
        std::cerr << "[mpsay] engine file " << path << ":\n" << in.rdbuf() << "\n";
    }
    remove(path);
    return 0;
}

void remove_home(const std::string &home) { nftw(home.c_str(), remove_entry, 16, FTW_DEPTH | FTW_PHYS); }

void usage(const char *argv0) {
    fprintf(stderr,
            "usage: %s [-b mikropuhed] [-R resdir] [-v VOICE] [-o out.wav] [-r N] [-p N] [-t] [-d] [-l] [TEXT...]\n"
            "  -b PATH   the mikropuhed executable (default: next to resdir, or $MIKROPUHE_BIN)\n"
            "  -R DIR    resource directory with *.pu5, *.tul, tulkkain.tfg, settings.ini (default: $MIKROPUHE_RES or ./res)\n"
            "  -v VOICE  voice (pu5 file name without extension, e.g. mikko, riku, saga, petteri)\n"
            "  -o FILE   output WAV (default out.wav; - for stdout)\n"
            "  -r N      speed, SAPI scale -10..10 (default from settings.ini)\n"
            "  -p N      pitch, SAPI scale -10..10\n"
            "  -t        allow SAPI 5 / Mikropuhe tags in the text (otherwise '<' is replaced)\n"
            "  -d        debug output (also prints the engine's log)\n"
            "  -l        list voices\n"
            "TEXT is UTF-8, read from stdin if not given.\n",
            argv0);
}

}  // namespace

int main(int argc, char **argv) {
    std::string res = getenv("MIKROPUHE_RES") ? getenv("MIKROPUHE_RES") : "res";
    std::string bin = getenv("MIKROPUHE_BIN") ? getenv("MIKROPUHE_BIN") : "";
    std::string voice, out = "out.wav";
    bool tags = false, list = false;
    std::string prefix;
    int opt;
    while ((opt = getopt(argc, argv, "b:R:v:o:r:p:tdlh")) != -1) {
        switch (opt) {
        case 'b': bin = optarg; break;
        case 'R': res = optarg; break;
        case 'v': voice = optarg; break;
        case 'o': out = optarg; break;
        case 't': tags = true; break;
        case 'r': prefix += "<rate absspeed=\"" + std::to_string(atoi(optarg)) + "\"/>"; break;
        case 'p': prefix += "<pitch absmiddle=\"" + std::to_string(atoi(optarg)) + "\"/>"; break;
        case 'd': verbose = true; break;
        case 'l': list = true; break;
        default: usage(argv[0]); return opt == 'h' ? 0 : 2;
        }
    }
    if (bin.empty()) bin = res + "/../mikropuhed";
    if (list) return list_voices(res);

    std::string text;
    if (optind < argc) {
        for (int i = optind; i < argc; i++) text += (i > optind ? " " : "") + std::string(argv[i]);
    } else {
        text.assign(std::istreambuf_iterator<char>(std::cin), {});
    }
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        fprintf(stderr, "%s: no text to speak\n", argv[0]);
        return 1;
    }
    text = utf8_to_cp1252(text);
    if (!tags)
        for (char &c : text) if (c == '<' || c == '>') c = ' ';
    for (char &c : text) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    text = prefix + text;

    std::string home;
    try {
        std::vector<char> elf = read_file(bin);
        clear_pie_flag(elf);
        int fd = memfd_create("mikropuhed", MFD_CLOEXEC);
        if (fd < 0 || write(fd, elf.data(), elf.size()) != (ssize_t)elf.size()) throw std::runtime_error("memfd failed");

        home = make_home(res);
        setenv("HOME", home.c_str(), 1);

        std::string self = "/proc/self/fd/" + std::to_string(fd);
        void *h = dlopen(self.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            std::string err = dlerror();
            if (err.find("libpulse") != std::string::npos)
                err += " (mikropuhed needs PulseAudio's client library: install libpulse0 or similar)";
            throw std::runtime_error("loading " + bin + ": " + err);
        }
        link_map *lm = nullptr;
        dlinfo(h, RTLD_DI_LINKMAP, &lm);
        uintptr_t base = lm->l_addr;
        auto sym = [&](const char *n) { return reinterpret_cast<void *>(base + find_symbol(elf, n)); };

        using audio_cb = int (*)(short *, int, void *);
        auto settings_init = reinterpret_cast<long (*)()>(sym("_ZN8Settings4initEv"));
        auto client_init = reinterpret_cast<long (*)(void *, audio_cb, void *)>(
            sym("_ZN15MikropuheClient4initEPFiPsiPvEPFiPKcP8CTulkTyoilE"));
        auto client_set_voice = reinterpret_cast<long (*)(void *, const std::string &)>(
            sym("_ZN15MikropuheClient8setVoiceERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE"));
        auto client_speak = reinterpret_cast<long (*)(void *, const std::string &)>(
            sym("_ZN15MikropuheClient5speakERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE"));
        auto client_rate = reinterpret_cast<float (*)(void *)>(sym("_ZN15MikropuheClient13getSampleRateEv"));
        void *tulk_cb = sym("_Z20handleTulkkiCallbackPKcP8CTulkTyoil");
        void *client = sym("_ZL15mikropuheClient");

        settings_init();
        long r = client_init(client, collect_audio, tulk_cb);
        if (verbose) fprintf(stderr, "[mpsay] init = %ld, sample rate %g\n", r, client_rate(client));
        if (!voice.empty()) {
            r = client_set_voice(client, voice);
            if (verbose) fprintf(stderr, "[mpsay] setVoice(%s) = %ld\n", voice.c_str(), r);
        }
        r = client_speak(client, text);
        if (verbose) fprintf(stderr, "[mpsay] speak = %ld, %zu samples\n", r, samples.size());
        int rate = (int)(client_rate(client) + 0.5f);
        remove_home(home);
        home.clear();
        if (samples.empty()) { fprintf(stderr, "%s: no audio produced\n", argv[0]); return 1; }
        write_wav(out, samples, rate);
    } catch (const std::exception &e) {
        if (!home.empty()) remove_home(home);
        fprintf(stderr, "%s: %s\n", argv[0], e.what());
        return 1;
    }
    fflush(stdout);
    _exit(0);  // skip the engine's static destructors
}

# sbx template for edax: the stock agent image ships make but no C compiler, and the kit allows
# no package mirrors, so the toolchain is baked in here. Rebuild and load with:
#   docker build -t edax-sandbox:3 .box && docker save edax-sandbox:3 -o /tmp/edax-sandbox.tar \
#     && sbx template load /tmp/edax-sandbox.tar
FROM docker/sandbox-templates:claude-code-docker

USER root
# Toolchain, then the profiling/ARM tools ranked in docs/TODO.md:
#   valgrind   cachegrind/callgrind: deterministic cache + instruction simulation, no privileges
#   perf       hardware counters, if the sandbox VM exposes them (check: perf stat -e cycles true)
#   gdb        for the day a wrong score shows up
#   qemu-user + gcc-aarch64-linux-gnu + libc6-dev-arm64-cross
#              build *and run* aarch64 binaries: correctness only, emulated timings are meaningless
RUN apt-get update \
    && apt-get install -y --no-install-recommends clang llvm libclang-rt-dev gcc libc6-dev \
       valgrind gdb linux-perf \
       qemu-user gcc-aarch64-linux-gnu libc6-dev-arm64-cross \
    && rm -rf /var/lib/apt/lists/*
# clang's aarch64 profile runtime, so `clang --target=aarch64-linux-gnu -fprofile-instr-generate`
# links and an ARM-built PGO profile can be trained under qemu (counts are exact, timing is not).
# Only that one .a is lifted out of the arm64 package: installing libclang-rt-21-dev:arm64 conflicts
# with, and removes, the x86 runtime that the x86 PGO build needs.
RUN dpkg --add-architecture arm64 \
    && sed -i 's/^Types: deb$/Types: deb\nArchitectures: amd64/' /etc/apt/sources.list.d/ubuntu.sources \
    && . /etc/os-release \
    && printf 'Types: deb\nURIs: http://ports.ubuntu.com/ubuntu-ports\nSuites: %s %s-updates\nComponents: main universe\nArchitectures: arm64\nSigned-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg\n' \
       "$VERSION_CODENAME" "$VERSION_CODENAME" > /etc/apt/sources.list.d/arm64.sources \
    && apt-get update && cd /tmp && apt-get download "libclang-rt-$(clang -dumpversion | cut -d. -f1)-dev:arm64" \
    && dpkg-deb -x libclang-rt-*_arm64.deb rt \
    && d="$(clang -print-resource-dir)/lib/aarch64-unknown-linux-gnu" && mkdir -p "$d" \
    && cp rt/usr/lib/llvm-*/lib/clang/*/lib/linux/libclang_rt.profile-aarch64.a "$d/libclang_rt.profile.a" \
    && rm -rf rt libclang-rt-*.deb /var/lib/apt/lists/*
USER agent

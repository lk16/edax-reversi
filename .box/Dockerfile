# sbx template for edax: the stock agent image ships make but no C compiler, and the kit allows
# no package mirrors, so the toolchain is baked in here. Rebuild and load with:
#   docker build -t edax-sandbox:2 .box && docker save edax-sandbox:2 -o /tmp/edax-sandbox.tar \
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
USER agent

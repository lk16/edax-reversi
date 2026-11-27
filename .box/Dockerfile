# sbx template for edax: the stock agent image ships make but no C compiler, and the kit allows
# no package mirrors, so the toolchain is baked in here. Rebuild and load with:
#   docker build -t edax-sandbox:1 .box && docker save edax-sandbox:1 -o /tmp/edax-sandbox.tar \
#     && sbx template load /tmp/edax-sandbox.tar
FROM docker/sandbox-templates:claude-code-docker

USER root
RUN apt-get update \
    && apt-get install -y --no-install-recommends clang llvm libclang-rt-dev gcc libc6-dev \
    && rm -rf /var/lib/apt/lists/*
USER agent

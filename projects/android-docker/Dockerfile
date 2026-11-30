FROM ubuntu:22.04

ARG APT_MIRROR=http://mirrors.aliyun.com/ubuntu
RUN sed -i "s@http://archive.ubuntu.com/ubuntu@${APT_MIRROR}@g; s@http://security.ubuntu.com/ubuntu@${APT_MIRROR}@g" /etc/apt/sources.list

ARG DEBIAN_FRONTEND=noninteractive

# AOSP Android 14 官方编译依赖 + Rockchip RK3576 SDK 额外依赖
RUN apt-get update && apt-get install -y --no-install-recommends \
      git-core gnupg flex bison build-essential zip curl zlib1g-dev \
      libc6-dev-i386 libncurses5 libncurses-dev libtinfo5 lib32ncurses5-dev \
      x11proto-core-dev libx11-dev lib32z1-dev libgl1-mesa-dev libxml2-utils \
      xsltproc unzip fontconfig \
      python3 python-is-python3 python3-pip python3-setuptools \
      python2 libpython2-dev \
      rsync bc ccache lz4 liblz4-tool libssl-dev libelf-dev libudev-dev \
      device-tree-compiler u-boot-tools swig uuid-dev kmod cpio \
      dosfstools mtools e2fsprogs android-sdk-libsparse-utils \
      patchelf chrpath expect diffstat \
      jq file wget vim less sudo locales openssh-client \
      openjdk-17-jdk-headless \
    && rm -rf /var/lib/apt/lists/*

RUN locale-gen en_US.UTF-8 && update-locale LANG=en_US.UTF-8
ENV LANG=en_US.UTF-8 LANGUAGE=en_US.UTF-8 LC_ALL=en_US.UTF-8

# 与宿主 jluo 相同的 uid/gid (1000)，保证 bind mount 出来的产物属主正确
RUN groupadd -g 1000 builder && \
    useradd -m -u 1000 -g 1000 -s /bin/bash builder && \
    echo "builder ALL=(ALL) NOPASSWD:ALL" > /etc/sudoers.d/builder && \
    chmod 0440 /etc/sudoers.d/builder

USER builder
WORKDIR /home/builder

ENV USE_CCACHE=1 \
    CCACHE_DIR=/home/builder/.ccache \
    CCACHE_EXEC=/usr/bin/ccache \
    CCACHE_MAXSIZE=50G

RUN ccache -M 50G >/dev/null

WORKDIR /home/builder/android
CMD ["/bin/bash"]

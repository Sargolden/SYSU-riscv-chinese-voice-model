FROM ubuntu:22.04

LABEL maintainer="Haoyu Huang"

# 设置非交互前端，避免安装过程中卡在时区选择等界面
ENV DEBIAN_FRONTEND=noninteractive

# 1. 安装系统级依赖
# 新增: python3, python3-pip, python3-venv
# 新增: portaudio19-dev (PyAudio 的必要依赖，没有它 pip install pyaudio 会失败)
# 新增: libsndfile1 (音频处理常用库，sherpa_onnx 可能需要)
RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    git \
    wget \
    nano \
    gcc-riscv64-linux-gnu \
    g++-riscv64-linux-gnu \
    python3 \
    python3-pip \
    python3-dev \
    portaudio19-dev \
    libsndfile1 \
    && rm -rf /var/lib/apt/lists/*

# 设置工作目录
WORKDIR /app

# 2. 安装 Python 库
# 建议先升级 pip
# llama-cpp-python 编译可能较慢，请耐心等待
RUN pip3 install --no-cache-dir --upgrade pip && \
    pip3 install --no-cache-dir \
    pyaudio \
    sherpa-onnx \
    llama-cpp-python

# 3. 如果你的应用需要对外提供服务（例如 Web 界面），在这里暴露端口
# EXPOSE 8080 

CMD ["/bin/bash"]

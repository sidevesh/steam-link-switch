FROM debian:stable-slim
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends gcc-aarch64-linux-gnu libc6-dev-arm64-cross qemu-user python3 make gcc libc6-dev pkg-config libavcodec-dev libavutil-dev ffmpeg >/dev/null && rm -rf /var/lib/apt/lists/*

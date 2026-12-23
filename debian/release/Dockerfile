FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install --no-install-recommends -y \
        build-essential \
        cmake \
        dbus \
        dpkg-dev \
        desktop-file-utils \
        gnome-keyring \
        libdbus-1-dev \
        libsecret-1-dev \
        libssl-dev \
        qt6-base-dev \
        qt6-svg-dev \
    && rm -rf /var/lib/apt/lists/*

# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

# NOTE: After changing this file, please remember to update the Docker image on
# Docker Hub (for more information, check the help message of 
# tools/ci/build-docker-images.sh script).

FROM ubuntu:24.04

ENV CI_WORKDIR=/workdir
WORKDIR ${CI_WORKDIR}

RUN apt-get update && \
    env DEBIAN_FRONTEND=noninteractive \
    apt-get install -y python3-pip git libmbedtls-dev libssl-dev zlib1g-dev \
        python3 libpython3-dev wget valgrind curl cmake build-essential tshark \
        file python3-venv

RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc-12 g++-12 \
    gcc-13 g++-13 \
    gcc-14 g++-14 \
    clang-17 \
    clang-18 \
    clang-19 \
    && rm -rf /var/lib/apt/lists/*

# set up Python3 venv
COPY requirements.txt requirements.txt
COPY tools/test-framework-tools/tools tools/test-framework-tools/tools
COPY tests/integration/framework tests/integration/framework
RUN python3 -m venv "${CI_WORKDIR}/venv"
RUN . "${CI_WORKDIR}/venv/bin/activate" && \
    pip install --upgrade pip && \
    pip install -r requirements.txt

# Allow dumpcap to capture packets when running as nobody.
RUN setcap cap_net_raw=ep "$(command -v dumpcap)"

# Match the Kubernetes runner helper's UID/GID for shared checkout ownership.
RUN chown -R 65534:65534 "${CI_WORKDIR}"
ENV HOME=${CI_WORKDIR}
USER 65534

ENTRYPOINT ["/bin/bash", "-c", ". \"${CI_WORKDIR}/venv/bin/activate\" && exec \"$@\"", "--"]

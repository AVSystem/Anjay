# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

# NOTE: After changing this file, please remember to update the Docker image on
# Docker Hub (for more information, check the help message of 
# tools/ci/build-docker-images.sh script).

FROM rockylinux/rockylinux:9

ENV CI_WORKDIR=/workdir
WORKDIR ${CI_WORKDIR}

RUN dnf update -y && \
    dnf install -y --allowerasing python3.11-pip git openssl-devel zlib-devel \
                   python3.11 python3.11-devel wget openssl valgrind curl cmake \
                   gcc gcc-c++ wireshark-cli which 'dnf-command(config-manager)'
RUN dnf config-manager --set-enabled crb && \
    dnf install -y epel-release && \
    dnf install -y mbedtls-devel

RUN dnf install -y gcc clang

# set up Python3 venv
COPY requirements.txt requirements.txt
COPY tools/test-framework-tools/tools tools/test-framework-tools/tools
COPY tests/integration/framework tests/integration/framework

RUN python3.11 -m venv "${CI_WORKDIR}/venv"
RUN . "${CI_WORKDIR}/venv/bin/activate" && \
    pip install --upgrade pip && \
    pip install -r requirements.txt

# Allow dumpcap execution even when the runtime omits supplementary groups.
RUN chmod o+x "$(command -v dumpcap)" && \
    setcap cap_net_raw=ep "$(command -v dumpcap)"

# Match the Kubernetes runner helper's UID/GID for shared checkout ownership.
RUN usermod -aG wireshark nobody && \
    chown -R 65534:65534 "${CI_WORKDIR}"
ENV HOME=${CI_WORKDIR}
# Keep the supplementary wireshark group.
USER 65534

ENTRYPOINT ["/bin/bash", "-c", ". \"${CI_WORKDIR}/venv/bin/activate\" && exec \"$@\"", "--"]

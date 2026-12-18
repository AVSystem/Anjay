# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.


FROM ubuntu:24.04

ENV CI_WORKDIR=/workdir
WORKDIR ${CI_WORKDIR}

RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive \
    apt-get install -yq git build-essential cmake zlib1g-dev doxygen python3 \
        libpython3-dev libssl-dev python3-pip clang-tools valgrind opensc \
        libengine-pkcs11-openssl docker.io nodejs curl jq automake python3-venv
COPY requirements.txt .
COPY tools/test-framework-tools/tools/ ./tools/test-framework-tools/tools
COPY tests/integration/framework/ ./tests/integration/framework
RUN python3 -m venv "${CI_WORKDIR}/venv"
RUN . "${CI_WORKDIR}/venv/bin/activate" && \
    pip install --upgrade pip && \
    pip install -r requirements.txt
ENTRYPOINT ["/bin/bash", "-c", ". \"${CI_WORKDIR}/venv/bin/activate\" && exec \"$@\"", "--"]

RUN $(which echo) -e "                                                      \n\
                                                                            \n\
    set -e                                                                  \n\
    TMPDIR=\"$(mktemp -d)\"                                                 \n\
    pushd \"$TMPDIR\"                                                       \n\
        git clone https://github.com/ARMmbed/mbedtls.git                    \n\
        cd mbedtls                                                          \n\
        git checkout v3.1.0                                                 \n\
        scripts/config.py set MBEDTLS_USE_PSA_CRYPTO                        \n\
        cmake -DUSE_SHARED_MBEDTLS_LIBRARY=On -DCMAKE_INSTALL_PREFIX=/usr . \n\
        make                                                                \n\
        make install                                                        \n\
    popd                                                                    \n\
    rm -rf \"$TMPDIR\"                                                      \n\
                                                                            \n\
" | bash

# Match the Kubernetes runner helper's UID/GID for shared checkout ownership.
RUN chown -R 65534:65534 "${CI_WORKDIR}"

ENV HOME=${CI_WORKDIR}
USER 65534

FROM quay.io/fedora/fedora:45

LABEL org.opencontainers.image.title="wetypex-slim RPM builder" \
      org.opencontainers.image.description="Fedora 45 build environment for wetypex-slim" \
      org.opencontainers.image.base.name="quay.io/fedora/fedora:45"

# Bootstrap the packaging tools first, then let dnf resolve BuildRequires from
# packaging/wetypex-slim.spec so the image and spec cannot drift apart.
RUN dnf install -y --setopt=install_weak_deps=False \
        bash coreutils dnf-plugins-core findutils gzip rpm-build rpmdevtools tar \
    && dnf clean all

COPY packaging/wetypex-slim.spec /tmp/wetypex-slim.spec

RUN dnf builddep -y /tmp/wetypex-slim.spec \
    && rm -f /tmp/wetypex-slim.spec \
    && dnf clean all

WORKDIR /workspace
CMD ["bash"]

# ====================
# Kurento Media Server
# ====================
#
# This Docker image is used to run an instance of Kurento Media Server.
#
#
#
# Build Command
# =============
#
# Run:
#
#     docker build [Args...] --tag kurento/kurento-media-server:latest .
#
#
#
# Build Arguments
# ---------------
#
# --build-arg UBUNTU_CODENAME=<UbuntuCodename>
#
#   <UbuntuCodename> is like "focal".
#
#   Optional. Default: "focal".
#
# --build-arg KMS_VERSION=<KmsVersion>
#
#   <KmsVersion> is like "7.0.0".
#   Alternatively, "dev" is used to build a nightly version of Kurento.
#
#   Optional. Default: "dev".
#
# --build-arg APT_ARGS=<AptArguments>
#
#   <AptArguments> is a string with arguments that will be passed to all
#   executions of `apt-get`.
#
#   Example: To Use an Apt package proxy
#   Doc: http://manpages.ubuntu.com/manpages/man1/apt-transport-http.1.html#options
#
#       APT_ARGS='-o Acquire::http::Proxy=http://user:pass@host:port/'
#
#   Optional. Default: None.
#
#
#
# Run Command
# ===========
#
# Run:
#
#     docker run --name kurento --network host kurento/kurento-media-server:latest
#
# Then, you can follow the logs with the `docker logs` command:
#
#     docker logs --follow kms >"kms-$(date '+%Y%m%dT%H%M%S').log" 2>&1



# Global arguments for FROM.
ARG UBUNTU_CODENAME="noble"
ARG TARGETPLATFORM


# Stage: Base system configuration
# ================================

FROM --platform=$TARGETPLATFORM ubuntu:${UBUNTU_CODENAME} AS ubuntu_base

ARG APT_ARGS=""



# Stage: Install and prepare
# ==========================

FROM ubuntu_base

LABEL maintainer="Juan Navarro <juan.navarro@gmx.es>"

ARG UBUNTU_CODENAME

ARG KMS_VERSION="dev"

# Configure environment:
# Run apt-get/dpkg without interactive dialogue.
ARG DEBIAN_FRONTEND=noninteractive
# Set the default locale for all commands.
ENV LANG="C.UTF-8"

# Install tools:
# * ca-certificates: For HTTPS requests (e.g. with PlayerEndpoint).
# * curl: For `healthchecker.sh`.
# * dnsutils: For `dig` in `getmyip.sh`.
# * gnupg: For `apt-key adv` (Since Ubuntu 18.04).
# * nano: Not required but useful for edits while troubleshooting.
RUN \
apt-get $APT_ARGS update && apt-get $APT_ARGS install --no-install-recommends --yes \
    ca-certificates \
    curl \
    dnsutils \
    gnupg \
    nano \
&& rm -rf /var/lib/apt/lists/*

# Add Kurento repository key for apt-get.
RUN \
gpg -k && \
gpg --no-default-keyring \
    --keyring /etc/apt/keyrings/kurento.gpg \
    --keyserver hkp://keyserver.ubuntu.com:80 \
    --recv-keys 234821A61B67740F89BFD669FC8A16625AFA7A83

# Add Kurento repository line for apt-get.
RUN \
echo "deb [signed-by=/etc/apt/keyrings/kurento.gpg] http://ubuntu.openvidu.io/$KMS_VERSION $UBUNTU_CODENAME main" \
    >/etc/apt/sources.list.d/kurento.list

# Cache-busting argument for all layers that install packages from the Kurento
# repository. The CI job sets it to a digest of the Apt repository state, so
# that these layers are rebuilt whenever new packages are published, instead of
# reusing a cached layer that contains an older version of the packages.
# NOTE: Must be declared *after* the layers that are safe to cache (base tools,
# repository key and repository line), and *before* the first layer that
# installs something from the Kurento repository.
# NOTE: BuildKit exposes every declared ARG to the `RUN` instructions that
# follow, so a different value makes all of them miss the cache.
ARG KMS_APT_STATE="unset"

# Apply the latest Ubuntu updates (security fixes for glibc, GLib, OpenSSL,
# etc.) on top of the base image, which can be weeks old.
# NOTE: Placed after KMS_APT_STATE so this layer is not reused from the build
# cache forever: it is rebuilt every time new Kurento packages are published.
RUN \
apt-get $APT_ARGS update && apt-get $APT_ARGS upgrade --yes \
&& rm -rf /var/lib/apt/lists/*

# Install GStremer Rust rtp plugins (custom build for kurento, needed for AV1 RTP support)
RUN \ 
apt-get $APT_ARGS update  \
&& apt-get $APT_ARGS install --no-install-recommends --yes gst-plugin-rtp

# Install Kurento Media Server.
RUN \
apt-get $APT_ARGS update && apt-get $APT_ARGS install --no-install-recommends --yes \
    kurento-media-server \
&& rm -rf /var/lib/apt/lists/*

# Install additional modules.
# These might not be all available, so install separately and allow errors.
RUN \
apt-get $APT_ARGS update \
&& for PACKAGE in \
    kurento-module-chroma \
    kurento-module-crowddetector \
    kurento-module-datachannelexample \
    kurento-module-markerdetector \
    kurento-module-platedetector \
    kurento-module-pointerdetector \
    kurento-module-videosampler ; \
do \
    apt-get $APT_ARGS install --no-install-recommends --yes "$PACKAGE" || true ; \
done \
&& rm -rf /var/lib/apt/lists/*

# Install additional tools that are indirectly used by some GStreamer plugins:
# * gstreamer-tools: Allows running the command `gst-inspect`.
#   Useful for troubleshooting and debugging installed GStreamer plugins.
# * gstreamer-x: Video rendering plugins for X11 and Pango.
#   Needed by some overlay elements like "textoverlay".
RUN \
apt-get $APT_ARGS update && apt-get $APT_ARGS install --no-install-recommends --yes \
    gstreamer1.0-tools \
    gstreamer1.0-x \
&& rm -rf /var/lib/apt/lists/*

# Add Ubuntu debug repository key for apt-get.
RUN \
apt-get $APT_ARGS update && apt-get $APT_ARGS install --no-install-recommends --yes \
    ubuntu-dbgsym-keyring \
|| apt-key adv \
    --keyserver hkp://keyserver.ubuntu.com:80 \
    --recv-keys F2EDC64DC5AEE1F6B9C621F0C8CAB6595FDFF622 \
&& rm -rf /var/lib/apt/lists/*

# Add Ubuntu debug repository line for apt-get.
RUN \
echo "deb http://ddebs.ubuntu.com $UBUNTU_CODENAME main restricted universe multiverse" >/etc/apt/sources.list.d/ddebs.list \
&& echo "deb http://ddebs.ubuntu.com ${UBUNTU_CODENAME}-updates main restricted universe multiverse" >>/etc/apt/sources.list.d/ddebs.list

# Install debug packages.
# The debug packages repository fails very often due to bad server state, or
# because ddebs.ubuntu.com has not yet published dbgsym packages that match the
# base libraries already updated in the regular Ubuntu repositories.
# Debug symbols are optional at runtime, so if this step fails, print a visible
# warning and continue. Only this step is allowed to fail: the packages that are
# required to run Kurento are installed in the steps above, which do fail the
# build on error.
RUN \
{ \
    apt-get $APT_ARGS update \
    && apt-get $APT_ARGS install --no-install-recommends --yes \
        kurento-dbg ; \
} \
|| { \
    printf '\033[1;31m%s\033[0m\n' \
        'WARNING: kurento-dbg could not be installed.' \
        'This usually happens because ddebs.ubuntu.com has not yet published' \
        'updated dbgsym packages that match the installed library versions.' \
        'Debug symbols will be missing from this image.' \
        'You can retry the build later, once ddebs.ubuntu.com catches up.'; \
} \
; rm -rf /var/lib/apt/lists/*

# Expose default Kurento RPC control port.
EXPOSE 8888

COPY entrypoint.sh /
COPY getmyip.sh /
COPY healthchecker.sh /

HEALTHCHECK --start-period=15s --interval=30s --timeout=3s --retries=1 CMD /healthchecker.sh

ENTRYPOINT ["/entrypoint.sh"]

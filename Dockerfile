FROM stagex/pallet-gcc-gnu-gnu:sx2026.11.1@sha256:7c3726b921c4478d6eb95ab73edca3e185bc710e61005f4cf661267816fda0da AS builder
COPY --from=stagex/core-curl:sx2026.11.1@sha256:c6da68f9257b13f640f8970c93e0363f1608f7d90b59a967177483a857e31044 . /
COPY --from=stagex/core-openssl:sx2026.11.1@sha256:2e56d387d0e5c88eff6da59ad71bfe79cfe0d37b4faf701167a58d204fc8f7e8 . /
COPY --from=stagex/core-ca-certificates:sx2026.11.1@sha256:bb148429064735da38c82a8f6961494ec8337261318466d7bc0ed736f82cf606 . /
COPY --from=stagex/user-patch:sx2026.11.1@sha256:3ee30f7804a7531803b2f5f51dc224202f6cee6f1cda221c1693b7a389a423b6 . /
COPY --from=stagex/core-cmake:sx2026.11.1@sha256:56e44ecaa9b91e762c5267d50b4eca0eca303cf430d5bf0928bf9dca872aab54 . /
COPY --from=stagex/pallet-rust:sx2026.11.1@sha256:2125e05dcf1b334a7ab4ce7be0d22ff2e8f4e0ef3e5b8c3337c3df9759d2b0d1 . /

ENV TARGET="x86_64-pc-linux-musl"
WORKDIR /monero
COPY . .

RUN make -C contrib/depends -j$(nproc) download-linux NO_WALLET=1

RUN make -C contrib/depends -j$(nproc) HOST="${TARGET}" NO_WALLET=1

RUN cmake --toolchain "contrib/depends/${TARGET}/share/toolchain.cmake" -S . -B build \
        -DSTACK_TRACE=OFF \
        -DUSE_DEVICE_TREZOR=OFF \
        -DSTATIC_FLAGS="-static-pie" && \
    cmake --build build --target daemon --parallel $(nproc)

FROM scratch

COPY --from=builder /monero/build/bin/monerod /

EXPOSE 18080
EXPOSE 18081

ENTRYPOINT ["/monerod"]
CMD ["--p2p-bind-ip=0.0.0.0", "--p2p-bind-port=18080", "--rpc-bind-ip=0.0.0.0", "--rpc-bind-port=18081", "--non-interactive", "--confirm-external-bind"]

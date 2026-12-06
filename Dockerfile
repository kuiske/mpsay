# check=skip=FromPlatformFlagConstDisallowed
# Builds mpsay and fetches Mikropuhe into the image. Mikropuhe is free for non-commercial use
# only and is not redistributable: keep the resulting image to yourself.
#
#   docker build --platform linux/amd64 -t mpsay .
#   docker run --rm --platform linux/amd64 mpsay -v mikko -o - "Hei maailma." > hei.wav
FROM --platform=linux/amd64 debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ make curl ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile ./
COPY src/ src/
RUN make setup

FROM --platform=linux/amd64 debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends libpulse0 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/mpsay /usr/local/bin/mpsay
COPY --from=build /src/mikropuhe /opt/mikropuhe
ENV MIKROPUHE_RES=/opt/mikropuhe/res
ENTRYPOINT ["mpsay"]

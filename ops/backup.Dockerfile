FROM debian:bookworm-slim

ARG MONGODB_TOOLS_VERSION=100.12.2

RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates curl tar \
    && curl --fail --location --silent --show-error \
        "https://fastdl.mongodb.org/tools/db/mongodb-database-tools-debian12-x86_64-${MONGODB_TOOLS_VERSION}.tgz" \
        --output /tmp/mongodb-tools.tgz \
    && mkdir -p /tmp/mongodb-tools \
    && tar -xzf /tmp/mongodb-tools.tgz --strip-components=2 -C /tmp/mongodb-tools \
        "mongodb-database-tools-debian12-x86_64-${MONGODB_TOOLS_VERSION}/bin/mongodump" \
        "mongodb-database-tools-debian12-x86_64-${MONGODB_TOOLS_VERSION}/bin/mongorestore" \
    && install -m 0755 /tmp/mongodb-tools/mongodump /usr/local/bin/mongodump \
    && install -m 0755 /tmp/mongodb-tools/mongorestore /usr/local/bin/mongorestore \
    && rm -rf /tmp/mongodb-tools /tmp/mongodb-tools.tgz /var/lib/apt/lists/*

WORKDIR /app
COPY ops ./ops
RUN mkdir -p /backups
ENTRYPOINT []

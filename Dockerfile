FROM postgres:18

# Install build dependencies
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    postgresql-server-dev-18 \
    clang \
    llvm-dev \
    && rm -rf /var/lib/apt/lists/*

# Copy source and build
WORKDIR /build/pg_ledger
COPY Makefile pg_ledger.control ./
COPY sql/ sql/
COPY src/ src/

RUN make PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config \
    && make install PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config

# Copy test files
COPY test/ test/

# Ensure the extension is trusted for loading
RUN echo "shared_preload_libraries = ''" >> /usr/share/postgresql/18/postgresql.conf.sample

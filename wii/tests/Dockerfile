# The compiler and everything libs/build.sh needs.
# devkitpro/devkitppc:20261102, fixed so that every run builds the same way.
FROM devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868
RUN apt-get update && apt-get install -y --no-install-recommends \
	ca-certificates curl dpkg-dev g++ make patch python3 xz-utils zip && rm -rf /var/lib/apt/lists/*

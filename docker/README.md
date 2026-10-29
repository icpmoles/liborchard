# Containers

Two images, so that building the documentation and running the tests need nothing on
the host but Docker:

| image | folder | default command | output |
|-------|--------|-----------------|--------|
| `orchard-docs` | [docs](docs/README.md) | `docs/build-docs.sh` | `public/` (HTML and PDF) |
| `orchard-tests` | [tests](tests/README.md) | `scripts/run-tests.sh` | `build/tests`, `build/twister` |

Both are based on Ubuntu 26.04 and work the same way: the image holds only the tools,
and the repository is mounted at `/src` when the container runs. Build and run them from
the repository root:

```sh
docker build -t orchard-docs docker/docs
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-docs

docker build -t orchard-tests docker/tests
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests
```

- `-v "$PWD:/src"` mounts the repository, so the output lands in your working tree.
- `-u "$(id -u):$(id -g)"` runs as your user, so the files it writes belong to you and not
  to root. The images set `HOME=/tmp` and mark the mounted repository as safe for git, so
  git works as any user.
- `--rm` removes the container when it exits. Nothing is kept in it.

The folder given to `docker build` is the build context. The Dockerfiles copy nothing
from it, so the context is only the Dockerfile itself.

Rebuild an image after its Dockerfile changes. Changes to the sources need no rebuild,
since they are mounted, not copied.

To run another command in the same environment, add it after the image name, for example
a shell:

```sh
docker run --rm -it -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests bash
```

#!/usr/bin/env bash
# Manage the persistent Fedora 45 build container and build RPMs.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"

ENGINE="${CONTAINER_ENGINE:-}"
if [[ -z "$ENGINE" ]]; then
  if command -v podman >/dev/null 2>&1; then
    ENGINE=podman
  elif command -v docker >/dev/null 2>&1; then
    ENGINE=docker
  else
    echo "error: podman or docker is required" >&2
    exit 1
  fi
fi

IMAGE="${WETYPEX_BUILDER_IMAGE:-localhost/wetypex-slim-builder:fedora45}"
CONTAINER_NAME="${WETYPEX_BUILDER_CONTAINER:-wetypex-slim-builder}"
CONTAINERFILE="$REPO_ROOT/Containerfile"
REFRESH_IMAGE=0

usage() {
  cat <<EOF
Usage: ${0##*/} [command]

Commands:
  rpm             Build source and binary RPMs into dist/rpm/ (default)
  image           Build or verify the persistent builder image
  shell           Open an interactive shell in the persistent build container
  exec -- CMD...  Run a command in the persistent build container
  start           Create/start the persistent build container
  stop            Stop the persistent build container
  status          Show builder image and container status
  reset           Remove the persistent container (the cached image is kept)
  reset --all     Remove the persistent container and builder image

Environment:
  CONTAINER_ENGINE              Container engine to use (default: podman, then docker)
  WETYPEX_BUILDER_IMAGE         Builder image name
  WETYPEX_BUILDER_CONTAINER     Persistent container name

Options:
  --refresh-image               Rebuild the builder image, then recreate the container (rpm/image/start)
  -h, --help                    Show this help
EOF
}

if [[ "${1:-}" == "--refresh-image" ]]; then
  REFRESH_IMAGE=1
  shift
fi

COMMAND="${1:-rpm}"
if [[ $# -gt 0 ]]; then
  shift
fi

case "$COMMAND" in
  -h|--help|help)
    usage
    exit 0
    ;;
  rpm|image|shell|exec|start|stop|status|reset)
    ;;
  *)
    echo "error: unknown command: $COMMAND" >&2
    usage >&2
    exit 2
    ;;
esac

if [[ "$COMMAND" != "reset" && "${1:-}" == "--refresh-image" ]]; then
  REFRESH_IMAGE=1
  shift
fi

mount_suffix=""
if [[ "$ENGINE" == "podman" ]]; then
  mount_suffix=":Z"
fi

run_as_args=()
if [[ "$ENGINE" == "docker" && "$(id -u)" -ne 0 ]]; then
  run_as_args=(--user "$(id -u):$(id -g)")
elif [[ "$ENGINE" == "podman" && "$(id -u)" -ne 0 ]]; then
  run_as_args=(--userns=keep-id)
fi

image_exists() {
  "$ENGINE" image inspect "$IMAGE" >/dev/null 2>&1
}

container_exists() {
  "$ENGINE" container inspect "$CONTAINER_NAME" >/dev/null 2>&1
}

ensure_image() {
  if [[ "$REFRESH_IMAGE" -eq 1 ]] || ! image_exists; then
    echo "==> Building builder image $IMAGE"
    "$ENGINE" build --pull=missing -t "$IMAGE" -f "$CONTAINERFILE" "$REPO_ROOT"
  fi
}

remove_container() {
  if container_exists; then
    "$ENGINE" rm -f "$CONTAINER_NAME" >/dev/null
  fi
}

ensure_container() {
  ensure_image

  local current_image_id container_image_id mounted_source
  current_image_id="$("$ENGINE" image inspect -f '{{.Id}}' "$IMAGE")"

  if container_exists; then
    container_image_id="$("$ENGINE" container inspect -f '{{.Image}}' "$CONTAINER_NAME")"
    mounted_source="$("$ENGINE" container inspect \
      -f '{{range .Mounts}}{{if eq .Destination "/workspace"}}{{.Source}}{{end}}{{end}}' \
      "$CONTAINER_NAME")"
    if [[ "$container_image_id" != "$current_image_id" || "$mounted_source" != "$REPO_ROOT" ]]; then
      echo "==> Recreating persistent container $CONTAINER_NAME"
      remove_container
    fi
  fi

  if ! container_exists; then
    echo "==> Creating persistent container $CONTAINER_NAME"
    "$ENGINE" create \
      --name "$CONTAINER_NAME" \
      "${run_as_args[@]}" \
      --workdir /workspace \
      -v "$REPO_ROOT:/workspace${mount_suffix}" \
      "$IMAGE" sleep infinity >/dev/null
  fi

  if [[ "$("$ENGINE" container inspect -f '{{.State.Running}}' "$CONTAINER_NAME")" != "true" ]]; then
    echo "==> Starting persistent container $CONTAINER_NAME"
    "$ENGINE" start "$CONTAINER_NAME" >/dev/null
  fi
}

exec_in_container() {
  ensure_container
  "$ENGINE" exec --workdir /workspace "$CONTAINER_NAME" "$@"
}

case "$COMMAND" in
  image)
    ensure_image
    echo "Builder image ready: $IMAGE"
    ;;
  start)
    ensure_container
    echo "Persistent container running: $CONTAINER_NAME"
    ;;
  rpm)
    ensure_container
    exec_in_container bash /workspace/packaging/rpmbuild.sh
    ;;
  shell)
    ensure_container
    if [[ -t 0 && -t 1 ]]; then
      "$ENGINE" exec -it --workdir /workspace "$CONTAINER_NAME" bash
    else
      echo "error: 'shell' requires an interactive terminal" >&2
      exit 1
    fi
    ;;
  exec)
    if [[ "${1:-}" == "--" ]]; then
      shift
    fi
    if [[ $# -eq 0 ]]; then
      echo "error: 'exec' requires a command" >&2
      exit 2
    fi
    exec_in_container "$@"
    ;;
  stop)
    if container_exists; then
      "$ENGINE" stop "$CONTAINER_NAME" >/dev/null || true
      echo "Stopped persistent container: $CONTAINER_NAME"
    else
      echo "Persistent container does not exist: $CONTAINER_NAME"
    fi
    ;;
  status)
    echo "Engine:    $ENGINE"
    if image_exists; then
      echo "Image:     $IMAGE ($("$ENGINE" image inspect -f '{{.Id}}' "$IMAGE" | cut -c1-12))"
    else
      echo "Image:     $IMAGE (not built)"
    fi
    if container_exists; then
      echo "Container: $CONTAINER_NAME ($("$ENGINE" container inspect -f '{{.State.Status}}' "$CONTAINER_NAME"))"
      echo "Workspace: $("$ENGINE" container inspect \
        -f '{{range .Mounts}}{{if eq .Destination "/workspace"}}{{.Source}}{{end}}{{end}}' \
        "$CONTAINER_NAME")"
    else
      echo "Container: $CONTAINER_NAME (not created)"
    fi
    ;;
  reset)
    if [[ "${1:-}" == "--all" ]]; then
      remove_container
      if image_exists; then
        "$ENGINE" rmi "$IMAGE"
      fi
      echo "Removed persistent container and builder image: $IMAGE"
    else
      remove_container
      echo "Removed persistent container: $CONTAINER_NAME"
    fi
    ;;
esac

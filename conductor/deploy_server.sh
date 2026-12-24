#!/bin/bash
set -euo pipefail

# Configuration
PROJECT_ID="${PROJECT_ID:-$(gcloud config get-value project 2>/dev/null || true)}"
INSTANCE_NAME="${INSTANCE_NAME:-qkmj-server}"
ZONE="${ZONE:-asia-east1-a}"
REGION="${REGION:-asia-east1}"
REPO_NAME="${REPO_NAME:-qkmj-repo}"
IMAGE_NAME="${IMAGE_NAME:-qkmj-server}"
LOCAL_MONGO_URI="${MONGO_URI:-}"

if [ -z "${PROJECT_ID}" ] || [ "${PROJECT_ID}" = "(unset)" ]; then
  echo "❌ Error: GCP PROJECT_ID is not set. Run 'gcloud config set project <PROJECT_ID>' or export PROJECT_ID." >&2
  exit 1
fi

# Safely single-quote a value for POSIX shell interpolation
shell_quote() {
  printf "'%s'" "${1//\'/\'\\\'\'}"
}

echo "🚀 Starting remote deployment to ${INSTANCE_NAME}..."

# Construct the full image path
IMAGE_PATH="${REGION}-docker.pkg.dev/${PROJECT_ID}/${REPO_NAME}/${IMAGE_NAME}:latest"
OVERRIDE_URI_QUOTED=$(shell_quote "${LOCAL_MONGO_URI}")

# Commands to run on the GCE instance
REMOTE_COMMANDS=$(cat <<EOF
  set -euo pipefail
  echo "Logging into Artifact Registry..."
  gcloud auth configure-docker "${REGION}-docker.pkg.dev" -q

  OVERRIDE_URI=${OVERRIDE_URI_QUOTED}
  if [ -n "\${OVERRIDE_URI}" ]; then
    echo "Using MONGO_URI override from local environment."
    CURRENT_URI="\${OVERRIDE_URI}"
  else
    echo "Extracting current configuration..."
    CURRENT_URI=\$(docker inspect qkmj-server --format '{{range .Config.Env}}{{println .}}{{end}}' 2>/dev/null | grep '^MONGO_URI=' | cut -d'=' -f2- || echo "")
  fi

  if [ -z "\${CURRENT_URI}" ]; then
    echo "❌ Error: MONGO_URI is empty. Export MONGO_URI locally or ensure an existing qkmj-server container has MONGO_URI configured." >&2
    exit 1
  fi

  echo "Pulling latest image: ${IMAGE_PATH}"
  docker pull "${IMAGE_PATH}"

  docker network create qkmj-net 2>/dev/null || true

  echo "Restarting qkmj-server container..."
  docker stop qkmj-server || true
  docker rm qkmj-server || true

  docker run -d \
    --name qkmj-server \
    --network qkmj-net \
    --restart always \
    -p 7001:7001 \
    -e MONGO_URI="\${CURRENT_URI}" \
    "${IMAGE_PATH}"

  echo "✅ Server successfully restarted."
EOF
)

# Execute the commands via SSH using IAP tunnel
gcloud compute ssh "${INSTANCE_NAME}" \
  --zone="${ZONE}" \
  --tunnel-through-iap \
  --command="${REMOTE_COMMANDS}"

echo "🎉 Deployment to GCE complete!"

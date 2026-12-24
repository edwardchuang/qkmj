# Client Containerization & Cloud Run Deployment (`ttyd` + Cloud Run)

This document describes how the `qkmj` `ncursesw` CLI client is containerized with `ttyd` (web-based terminal) via `Dockerfile.client`, published to Google Artifact Registry, and deployed to Google Cloud Run.

---

## 1. Architecture

`ttyd` wraps the `qkmj` terminal process behind an HTTP/WebSocket server using the custom template `web/index.html`, enabling players to play directly in any modern browser without installing a local binary.

```mermaid
graph LR
    A["User Browser (HTTPS / WSS)"] --> B["Cloud Run (qkmj-client / ttyd)"]
    B --> C["Serverless VPC Access Connector"]
    C --> D["GCE Internal VM (qkmj-server / mjgps:7001)"]
    B -. "Optional HTTP/HTTPS" .-> E["AI Backend (AI_ENDPOINT / Agent Engine)"]
```

### Trade-offs

*   **Zero Installation & Cross-Platform:** Accessible from desktop and mobile browsers over HTTPS.
*   **Server-Side Binary Integrity:** Users interact strictly with terminal output; the `qkmj` binary runs inside your managed container.
*   **WebSocket Session Lifecycle:** Cloud Run terminates the container process if a user closes/refreshes the browser or exceeds the request timeout (`3600s` max). Because `mjgps` manages persistent accounts and MongoDB-backed sessions (`active_sessions`), players can immediately reconnect and log back in.
*   **Cost:** Active browser sessions keep CPU allocated while connected; configure `min-instances=0` to scale to zero when idle.

---

## 2. Multi-Stage `Dockerfile.client`

`Dockerfile.client` builds directly from the local repository context (`COPY . .`, including `.git` so CMake embeds `GIT_HASH`) using a two-stage Alpine Linux build:

1.  **Stage 1 (`alpine:latest AS builder`):**
    *   Installs `build-base`, `cmake`, `pkgconf`, `git`, `ncurses-dev`, `cjson-dev`, `curl-dev`, `linux-headers`.
    *   Copies the local repository (`COPY . .`).
    *   Configures and builds **only** the client target (`qkmj`) in Release mode without server/tool/test dependencies:
        ```bash
        cmake -S . -B build \
          -DCMAKE_BUILD_TYPE=Release \
          -DBUILD_SERVER=OFF \
          -DBUILD_TOOLS=OFF \
          -DBUILD_TESTING=OFF
        cmake --build build --target qkmj
        ```
2.  **Stage 2 (`alpine:latest` runtime):**
    *   Installs runtime packages: `ttyd`, `ncurses-libs`, `cjson`, `libcurl`, `ca-certificates`.
    *   Copies `/src/build/qkmj` and `web/index.html` into `/app`.
    *   Sets default environment variables: `SERVER_IP="127.0.0.1"`, `SERVER_PORT="7001"`, `PORT=8080`.
    *   Launches `ttyd`:
        ```sh
        exec ttyd -W -p ${PORT} -i index.html ./qkmj ${SERVER_IP} ${SERVER_PORT}
        ```

---

## 3. Local Build & Test

### Single Container (`Dockerfile.client`)

```bash
# Build from the repository root
docker build -f Dockerfile.client -t qkmj-client .

# Run against a local mjgps server on port 7001
docker run --rm -p 8080:8080 \
  -e SERVER_IP=host.docker.internal \
  -e SERVER_PORT=7001 \
  qkmj-client
# Open http://localhost:8080 in your browser
```

To enable AI autopilot inside the container, pass the AI environment variables (see [AI_PLAYER.md](AI_PLAYER.md)):

```bash
docker run --rm -p 8080:8080 \
  -e SERVER_IP=host.docker.internal \
  -e SERVER_PORT=7001 \
  -e AI_MODE=auto \
  -e AI_ENDPOINT=http://host.docker.internal:8000 \
  qkmj-client
```

### Full Local Stack (`docker-compose.yml`)

```bash
docker compose up --build
```

This starts `mongo` (`27017`), `server` (`Dockerfile.server`, `mjgps` on `7001`), and `client` (`Dockerfile.client`, `ttyd` + `qkmj` on `8080`).

---

## 4. Artifact Registry & Cloud Run Deployment

Images are published to **Google Artifact Registry** (`<REGION>-docker.pkg.dev/<PROJECT_ID>/qkmj-repo/qkmj-client`), automated via GitHub Actions (`.github/workflows/ci.yml`) and Cloud Build (`cloudbuild.yaml`).

### Option A: Terraform (`terraform/main.tf`, `terraform/variables.tf`)

The repository's Terraform configuration provisions the full GCP topology:
*   `google_artifact_registry_repository` (`qkmj-repo`) for `qkmj-server` and `qkmj-client` images.
*   `google_compute_instance` (`qkmj-server`, internal-only Container-Optimized OS VM running `mjgps`) protected by firewall rule `allow-qkmj-server` restricted to internal VPC ranges (`var.allowed_source_ranges`, default `["10.8.0.0/28", "10.128.0.0/9"]` — no public `0.0.0.0/0` exposure).
*   `google_vpc_access_connector` (`qkmj-vpc-connector`, CIDR `var.vpc_connector_cidr` default `"10.8.0.0/28"`) connecting Cloud Run to the internal GCE VM.
*   `google_cloud_run_v2_service` (`qkmj-client`) configured with:
    *   `timeout = "3600s"` (1-hour WebSocket session window)
    *   `container_port = 8080`
    *   Environment variables: `SERVER_IP` (internal IP of `qkmj-server`), `SERVER_PORT = "7001"`, and optional `AI_MODE` (`var.ai_mode`) & `AI_ENDPOINT` (`var.ai_endpoint`) via `dynamic "env"` blocks
    *   Optional public invoker IAM binding controlled by `var.allow_unauthenticated` (default `true`).

### Option B: Manual `gcloud` Build & Deploy

```bash
export REGION="asia-east1"
export PROJECT_ID="<your-gcp-project-id>"
export IMAGE="${REGION}-docker.pkg.dev/${PROJECT_ID}/qkmj-repo/qkmj-client:latest"

# Build and push to Artifact Registry
docker build -f Dockerfile.client -t "${IMAGE}" .
docker push "${IMAGE}"

# Deploy to Cloud Run
gcloud run deploy qkmj-client \
  --image "${IMAGE}" \
  --region "${REGION}" \
  --allow-unauthenticated \
  --port 8080 \
  --timeout=3600s \
  --set-env-vars "SERVER_IP=<mjgps-internal-ip>,SERVER_PORT=7001,AI_ENDPOINT=<optional-ai-endpoint>"
```

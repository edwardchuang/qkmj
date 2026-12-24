# Plan: GCP Cloud Deployment & CI/CD Integration

## Phase 1: Artifact Registry & GitHub Actions Setup
**Goal:** Establish the foundation for container image management and automated builds.

- [x] Task: Create Google Artifact Registry via Terraform. 1983a8a
- [x] Task: Configure GitHub Actions Secrets & IAM setup guide (including `roles/iam.serviceAccountUser`). 04592d0
- [x] Task: Implement CI workflow to build and test C/C++ (CTest + MongoDB 7.0) and Python integration tests (`tests/integration/`). 04592d0
- [x] Task: Implement PR-safe CD workflow to validate Docker builds on PRs and push images to Artifact Registry / GHCR on branch pushes. 04592d0
- [x] Task: Converge `cloudbuild.yaml` onto Google Artifact Registry (`${_REGION}-docker.pkg.dev/$PROJECT_ID/${_AR_REPO}`).
- [ ] Task: Conductor - User Manual Verification 'Phase 1: Artifact Registry & GitHub Actions Setup' (Protocol in workflow.md)

## Phase 2: Server Deployment (GCE)
**Goal:** Provision and deploy the `mjgps` server to Google Compute Engine.

- [x] Task: Finalize Terraform for internal-only GCE instance and VPC-restricted firewall (`allowed_source_ranges`, `vpc_connector_cidr`, no `0.0.0.0/0`). de1b633
- [x] Task: Implement deployment script (`conductor/deploy_server.sh`) with query-param-safe `MONGO_URI` extraction, override support, and input validation. de1b633
- [x] Task: Verify server connectivity and NUL-terminated JSON protocol probe (`tests/verify_gce_deployment.sh`). de1b633
- [ ] Task: Conductor - User Manual Verification 'Phase 2: Server Deployment (GCE)' (Protocol in workflow.md)

## Phase 3: Client Deployment (Cloud Run)
**Goal:** Deploy the `qkmj` client to Google Cloud Run.

- [x] Task: Finalize Terraform for Cloud Run v2 service (`timeout = "3600s"`, optional `AI_MODE` / `AI_ENDPOINT`, conditional `allUsers` IAM invoker). 0197b4e
- [x] Task: Implement deployment automation for Cloud Run (Terraform + Artifact Registry `cloudbuild.yaml`).
- [ ] Task: Verify client connectivity to the GCE server and AI backend in live GCP project.
- [ ] Task: Conductor - User Manual Verification 'Phase 3: Client Deployment (Cloud Run)' (Protocol in workflow.md)

## Phase 4: AI Agent Deployment (Agent Engine)
**Goal:** Deploy the Python AI Agent to GCP Vertex AI Agent Engine.

- [x] Task: Implement CI workflow for Python AI Agent (Python 3.12, `pytest`, `agent.deploy --dry-run`). cf660e1
- [x] Task: Implement CD workflow for Python AI Agent (`adk eval` and idempotent Vertex AI Agent Engine deployment). cf660e1
- [ ] Task: Verify Agent Engine connectivity and model response in live GCP project.
- [ ] Task: Conductor - User Manual Verification 'Phase 4: AI Agent Deployment (Agent Engine)' (Protocol in workflow.md)

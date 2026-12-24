variable "project_id" {
  description = "The Google Cloud Project ID"
  type        = string
}

variable "region" {
  description = "GCP Region"
  type        = string
  default     = "asia-east1"
}

variable "zone" {
  description = "GCP Zone"
  type        = string
  default     = "asia-east1-a"
}

variable "mongo_uri" {
  description = "The MongoDB connection string"
  type        = string
  sensitive   = true
}

variable "allowed_source_ranges" {
  description = "Internal CIDR ranges allowed to reach the QKMJ game server on TCP port 7001"
  type        = list(string)
  default     = ["10.8.0.0/28", "10.128.0.0/9"]
}

variable "vpc_connector_cidr" {
  description = "CIDR block (/28) for the Serverless VPC Access Connector"
  type        = string
  default     = "10.8.0.0/28"
}

variable "ai_mode" {
  description = "Optional AI mode for the QKMJ client (e.g., 'auto'); omitted when empty"
  type        = string
  default     = ""
}

variable "ai_endpoint" {
  description = "Optional AI Agent HTTP endpoint URL (local ADK or Vertex AI Agent Engine :query URL); omitted when empty"
  type        = string
  default     = ""
}

variable "allow_unauthenticated" {
  description = "Whether to grant public (allUsers) invoker access to the QKMJ Cloud Run client"
  type        = bool
  default     = true
}

# Game Host — k3s Production Deployment

This directory contains everything needed to deploy Game Host to a k3s cluster
with network-wide access, NodePort, Traefik Ingress, and Persistent Volumes.

## Architecture

```
┌─────────────────┐      ┌─────────────────────────────────────┐
│   External      │      │              k3s Cluster             │
│   Network       │      │                                       │
│  (any IP)       │      │  ┌─────────────┐  ┌──────────────┐  │
│                 │─────▶│  NodePort     │  │  Traefik     │  │
│  :30009 ───────▶│      │  Service      │──▶│  Ingress     │  │
│                 │      │  (30009)      │  │  (Traefik)   │  │
└─────────────────┘      │  ┌─────────────┐  │              │  │
                         │  │ GameHost    │  └──────┬───────┘  │
                         │  │ Pod x2      │         │          │
                         │  │ (33169)     │         │          │
                         │  └──────┬──────┘         │          │
                         │         │                │          │
                         │  ┌──────▼──────┐  ┌──────▼───────┐ │
                         │  │ PostgreSQL  │  │  Persistent  │ │
                         │  │ (5432)      │  │  Volumes     │ │
                         │  │ + PVC       │  │  (local-path)│ │
                         │  └─────────────┘  └──────────────┘ │
                         └────────────────────────────────────┘
```

## Prerequisites

- A running k3s cluster (single-node or multi-node)
- `kubectl` configured to point at the cluster
- Docker installed (to build the image)
- For single-node k3s: the `k3s-deploy.sh` script loads the image into containerd
- For multi-node: push the image to a container registry and update `k8s/app-deployment.yaml`

## Quick Deploy

```sh
cd /home/hydrogen/Work/bingo

# 1. Edit secrets (REQUIRED before production)
nano k8s/secret.yaml
# Change ADMIN_PIN and SECRET_KEY to strong values

# 2. Run the deploy script
./k8s/k3s-deploy.sh
```

## What Gets Deployed

| Resource | Name | Purpose |
|----------|------|---------|
| Namespace | `gamehost` | Isolated namespace |
| ConfigMap | `gamehost-config` | Non-sensitive configuration |
| Secret | `gamehost-secrets` | ADMIN_PIN, SECRET_KEY, DB credentials |
| PVC | `gamehost-data` | App data storage (5Gi, ReadWriteOnce) |
| PVC | `postgres-data` | PostgreSQL data storage (10Gi, ReadWriteOnce) |
| Deployment | `gamehost-postgres` | PostgreSQL 16 database |
| Service | `gamehost-postgres` | ClusterIP:5432 (internal only) |
| Deployment | `gamehost` | Game Host app (2 replicas) |
| Service | `gamehost` | **NodePort:30009** (network-wide) |
| Ingress | `gamehost` | Traefik ingress at `gamehost.local` |
| NetworkPolicy | `gamehost-network-policy` | Pod-level firewall |

## Network Access

### NodePort (recommended for testing)

The app is exposed via a NodePort service on port **30009** on every k3s node:

```sh
# From any machine on the same network as the k3s node:
http://<k3s-node-ip>:30009/
http://<k3s-node-ip>:30009/admin
http://<k3s-node-ip>:30009/tv
http://<k3s-node-ip>:30009/rules
http://<k3s-node-ip>:30009/health
```

### Ingress (requires DNS)

If you have DNS configured for `gamehost.local`:

```sh
# Add to /etc/hosts on client machines:
<k3s-node-ip>  gamehost.local

# Then access:
http://gamehost.local/
http://gamehost.local/admin
http://gamehost.local/tv
```

### kubectl port-forward (local testing only)

```sh
kubectl port-forward -n gamehost svc/gamehost 33169:80
# Then visit http://localhost:33169
```

## Persistent Volumes

Two PersistentVolumeClaims use k3s's default `local-path` storage class:

| PVC | Size | Mount Path | Use |
|-----|------|------------|-----|
| `gamehost-data` | 5Gi | `/app/data` | App data / SQLite fallback |
| `postgres-data` | 10Gi | `/var/lib/postgresql/data` | PostgreSQL database |

**Note:** `local-path` storage is `ReadWriteOnce`, so PostgreSQL is limited to 1 replica. For multi-replica PostgreSQL, use a shared storage class (NFS, Longhorn, etc.) or an external managed database.

## Security

- **NetworkPolicy:** Restricts pod-to-pod communication. GameHost pods accept ingress from Traefik and NodePort. PostgreSQL only accepts connections from GameHost pods.
- **Secrets:** ADMIN_PIN and SECRET_KEY are stored as Kubernetes Secrets. **Change the defaults** in `k8s/secret.yaml` before production use.
- **Non-root container:** The Dockerfile runs as user `gamehost`.
- **Read-only root filesystem:** Not enforced (app needs to write to `/app/data`), but the container user is non-root.

## Health Checks

| Endpoint | Purpose |
|----------|---------|
| `GET /live` | Liveness probe (container running) |
| `GET /ready` | Readiness probe (database connected) |
| `GET /health` | Overall health (DB status + game count) |

## Troubleshooting

```sh
# Check pod status
kubectl get pods -n gamehost

# Check service endpoints
kubectl get svc -n gamehost

# View logs
kubectl logs -n gamehost -l app=gamehost
kubectl logs -n gamehost -l app=gamehost-postgres

# Port-forward for debugging
kubectl port-forward -n gamehost svc/gamehost 33169:80

# Check PVC status
kubectl get pvc -n gamehost

# Describe ingress
kubectl describe ingress -n gamehost gamehost
```

## Production Checklist

- [ ] Edit `k8s/secret.yaml`: Change `ADMIN_PIN` and `SECRET_KEY`
- [ ] Edit `k8s/secret.yaml`: Set strong `POSTGRES_PASSWORD`
- [ ] Edit `k8s/configmap.yaml`: Set `CORS_ORIGINS` to your domain(s) instead of `*`
- [ ] Edit `k8s/ingress.yaml`: Change `gamehost.local` to your actual domain
- [ ] For multi-node: Push image to a registry and update `k8s/app-deployment.yaml`
- [ ] For HA PostgreSQL: Use a shared storage class or external managed database
- [ ] Configure TLS: Add a Certificate issuer (cert-manager) and TLS section to Ingress

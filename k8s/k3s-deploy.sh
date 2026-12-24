#!/usr/bin/env bash
set -euo pipefail

# =============================================================================
# Game Host — k3s Deployment Script
# =============================================================================
# Deploys the Game Host application to a k3s cluster with:
#   - Namespace, ConfigMap, Secret
#   - PostgreSQL with PersistentVolumeClaim
#   - GameHost app with PersistentVolumeClaim
#   - NodePort service (network-wide access on port 30009)
#   - Traefik Ingress
#   - NetworkPolicy
# =============================================================================

NAMESPACE="gamehost"
REGISTRY="${REGISTRY:-localhost}"
IMAGE_TAG="${IMAGE_TAG:-latest}"
FULL_IMAGE="${REGISTRY}/gamehost:${IMAGE_TAG}"

echo "============================================================"
echo "  Game Host — k3s Deployment"
echo "============================================================"
echo ""

# --- Prerequisites ---
echo "[1/7] Checking prerequisites..."
if ! command -v kubectl &> /dev/null; then
  echo "ERROR: kubectl not found. Please install kubectl."
  exit 1
fi

if ! kubectl cluster-info &> /dev/null; then
  echo "ERROR: Cannot connect to k3s cluster. Is kubectl configured?"
  exit 1
fi

echo "  kubectl connected to cluster."

# --- Build and load image ---
echo ""
echo "[2/7] Building Docker image..."
docker build -t "${FULL_IMAGE}" .

if kubectl get node k3s-master &> /dev/null || kubectl get node | grep -q master; then
  echo "  Single-node k3s detected. Loading image into containerd..."
  docker save "${FULL_IMAGE}" -o /tmp/gamehost.tar
  sudo k3s ctr images import /tmp/gamehost.tar
  rm -f /tmp/gamehost.tar
else
  echo "  Multi-node cluster. Push image to a registry instead:"
  echo "    docker push ${FULL_IMAGE}"
  echo "  Then update k8s/app-deployment.yaml with your image."
fi

echo "  Image ready: ${FULL_IMAGE}"

# --- Apply manifests ---
echo ""
echo "[3/7] Applying namespace..."
kubectl apply -f k8s/namespace.yaml

echo ""
echo "[4/7] Applying ConfigMap and Secret..."
kubectl apply -f k8s/configmap.yaml
kubectl apply -f k8s/secret.yaml
echo "  WARNING: Edit k8s/secret.yaml to change ADMIN_PIN and SECRET_KEY before production use!"

echo ""
echo "[5/7] Applying PersistentVolumeClaims..."
kubectl apply -f k8s/app-pvc.yaml
kubectl apply -f k8s/postgres-pvc.yaml

echo ""
echo "[6/7] Applying PostgreSQL..."
kubectl apply -f k8s/postgres-service.yaml
kubectl apply -f k8s/postgres-deployment.yaml

echo "  Waiting for PostgreSQL to be ready..."
kubectl wait --for=condition=ready pod -l app=gamehost-postgres -n gamehost --timeout=120s

echo ""
echo "[7/7] Applying GameHost app..."
kubectl apply -f k8s/app-deployment.yaml
kubectl apply -f k8s/app-service.yaml
kubectl apply -f k8s/ingress.yaml
kubectl apply -f k8s/networkpolicy.yaml

echo "  Waiting for GameHost to be ready..."
kubectl wait --for=condition=ready pod -l app=gamehost -n gamehost --timeout=120s

echo ""
echo "============================================================"
echo "  Deployment Complete!"
echo "============================================================"
echo ""
echo "Access the application:"
echo ""
echo "  NodePort (from any machine on the network):"
echo "    http://<k3s-node-ip>:30009/"
echo "    http://<k3s-node-ip>:30009/admin"
echo "    http://<k3s-node-ip>:30009/tv"
echo ""
echo "  Ingress (if DNS is configured for gamehost.local):"
echo "    http://gamehost.local/"
echo "    (Add gamehost.local to /etc/hosts pointing to your k3s node IP)"
echo ""
echo "  kubectl port-forward (for testing):"
echo "    kubectl port-forward -n gamehost svc/gamehost 33169:80"
echo "    # Then visit http://localhost:33169"
echo ""
echo "Default admin PIN: admin  (CHANGE THIS in k8s/secret.yaml!)"
echo ""

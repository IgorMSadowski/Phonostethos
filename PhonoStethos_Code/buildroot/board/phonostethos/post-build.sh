#!/bin/sh
set -e

# Corrigir permissões das chaves SSH (rsync do Buildroot perde-as)
if [ -d "${TARGET_DIR}/etc/ssh" ]; then
    chmod 600 "${TARGET_DIR}/etc/ssh/ssh_host_ed25519_key"  2>/dev/null || true
    chmod 600 "${TARGET_DIR}/etc/ssh/ssh_host_rsa_key"      2>/dev/null || true
    chmod 644 "${TARGET_DIR}/etc/ssh/ssh_host_ed25519_key.pub" 2>/dev/null || true
    chmod 644 "${TARGET_DIR}/etc/ssh/ssh_host_rsa_key.pub"     2>/dev/null || true
fi

"""Módulos previstos e ainda NÃO implementados. Cada um só declara o próprio estado, para a interface
mostrar "em desenvolvimento" sem simular nada.
"""
from __future__ import annotations

MODULOS = {
    "instalador": {
        "disponivel": False,
        "titulo": "Instalação pela ISO",
        "motivo": "Gerar a build a partir da ISO ainda é feito pelo fenix\\build.ps1. O launcher só detecta a build existente.",
    },
    "atualizacoes": {
        "disponivel": False,
        "titulo": "Atualizações",
        "motivo": "Não há canal de atualização configurado nem servidor confirmado.",
    },
    "mods": {
        "disponivel": False,
        "titulo": "Mod Loader",
        "motivo": "O runtime ainda não carrega mods. A aba fica reservada.",
    },
    "saves_backup": {
        "disponivel": False,
        "titulo": "Backup de saves",
        "motivo": "Cópia e restauração do Memory Card ainda não implementadas.",
    },
    "links": {
        "disponivel": False,
        "titulo": "Suporte e Discord",
        "motivo": "Nenhum link oficial confirmado pelo usuário até agora.",
    },
}


def estado() -> dict:
    return MODULOS

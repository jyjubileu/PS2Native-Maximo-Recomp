"""Módulos previstos e ainda NÃO implementados. Cada um só declara o próprio estado, para a interface
mostrar "em desenvolvimento" sem simular nada.
"""
from __future__ import annotations

from . import idioma

MODULOS = {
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
    """Os textos do idioma ativo (futuro.<módulo>.titulo|motivo); os do dicionário acima são a referência em pt-BR."""
    return {k: {**m, "titulo": idioma.t(f"futuro.{k}.titulo"), "motivo": idioma.t(f"futuro.{k}.motivo")} for k, m in MODULOS.items()}

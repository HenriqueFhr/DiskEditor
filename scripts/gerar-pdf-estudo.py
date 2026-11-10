"""
Gera docs/DiskEditor_Estudo_Interno.pdf, a documentacao de estudo interno.

Junta, nesta ordem:
  Parte I    docs/estudo/01_COMO_O_CODIGO_FUNCIONA.md  (fluxos e codigo)
  Parte II   docs/GUIA_DO_PROJETO.md                    (modulo a modulo)
  Parte III  docs/ARQUITETURA.md                        (regras e contratos)
  Apendice   o comentario de cabecalho de cada arquivo de include/, src/ e
             tests/, extraido do proprio codigo (sempre atual)

O Markdown vira HTML (pacote `markdown`) e o HTML vira PDF pelo Microsoft
Edge em modo headless, que ja vem no Windows.

uso:  python scripts/gerar-pdf-estudo.py
"""
from __future__ import annotations

import datetime
import glob
import html
import os
import re
import shutil
import subprocess
import sys
import tempfile

import markdown

RAIZ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SAIDA_PDF = os.path.join(RAIZ, "docs", "DiskEditor_Estudo_Interno.pdf")
EDGE = [
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
]

PARTES = [
    ("Parte I", "Como o código funciona", "docs/estudo/01_COMO_O_CODIGO_FUNCIONA.md"),
    ("Parte II", "Módulo a módulo", "docs/GUIA_DO_PROJETO.md"),
    ("Parte III", "Arquitetura: regras e contratos", "docs/ARQUITETURA.md"),
]

CAMADA_POR_PASTA = [
    ("nucleo", "Camada 0 — núcleo de apoio"),
    ("dispositivo", "Camada 1 — dispositivo"),
    ("particao", "Camada 2 — particionamento"),
    ("arquivos", "Camada 3 — sistemas de arquivos"),
    ("cli", "Camada 4 — linha de comando"),
    ("ui", "Camada 4 — interface gráfica"),
    ("didatico", "Camada 4 — modo didático"),
]


def ler(caminho: str) -> str:
    with open(os.path.join(RAIZ, caminho), encoding="utf-8", errors="replace") as f:
        return f.read()


def sem_referencias_externas(texto: str) -> str:
    """A documentacao interna nao cita a biblioteca de interface pelo nome."""
    texto = re.sub(r"Dear ImGui[^\s,.;)]*", "a biblioteca de interface", texto)
    texto = re.sub(r"\bImGui\b", "a biblioteca de interface", texto)
    return texto


def comentario_de_cabecalho(caminho: str) -> str:
    """O primeiro bloco de comentarios // do arquivo, sem a linha de titulo."""
    linhas = ler(caminho).splitlines()
    saida: list[str] = []
    for linha in linhas[:80]:
        s = linha.strip()
        if s.startswith("#pragma"):
            continue
        if s.startswith("//"):
            conteudo = s.lstrip("/").rstrip()
            if conteudo.startswith(" "):
                conteudo = conteudo[1:]
            saida.append(conteudo)
        elif not s and not saida:
            continue
        else:
            break
    # tira as reguas de tracos e a linha que repete o nome do arquivo
    saida = [l for l in saida if not re.fullmatch(r"\s*-{10,}\s*", l)]
    if saida and ("  -  " in saida[0] or saida[0].strip().endswith((".cpp", ".hpp"))):
        saida = saida[1:]
    while saida and not saida[0].strip():
        saida.pop(0)
    while saida and not saida[-1].strip():
        saida.pop()
    return sem_referencias_externas("\n".join(saida))


def secao_do_arquivo(caminho: str) -> str:
    partes = caminho.replace("\\", "/").split("/")
    if partes[0] == "tests":
        return "Testes"
    for pasta, nome in CAMADA_POR_PASTA:
        if pasta in partes:
            return nome
    return "Outros"


def apendice() -> str:
    arquivos = sorted(
        glob.glob(os.path.join(RAIZ, "include", "**", "*.hpp"), recursive=True)
        + glob.glob(os.path.join(RAIZ, "src", "**", "*.cpp"), recursive=True)
        + glob.glob(os.path.join(RAIZ, "tests", "*.hpp"))
        + glob.glob(os.path.join(RAIZ, "tests", "*.cpp"))
    )
    grupos: dict[str, list[tuple[str, str, int]]] = {}
    for absoluto in arquivos:
        rel = os.path.relpath(absoluto, RAIZ).replace("\\", "/")
        n = len(ler(rel).splitlines())
        grupos.setdefault(secao_do_arquivo(rel), []).append((rel, comentario_de_cabecalho(rel), n))

    ordem = [nome for _, nome in CAMADA_POR_PASTA] + ["Testes", "Outros"]
    out = ['<h1 id="apendice">Apêndice — Índice comentado dos arquivos</h1>',
           "<p>Para cada arquivo: o caminho, o número de linhas e o comentário de "
           "cabeçalho escrito no próprio código. O texto é extraído do código no "
           "momento em que este PDF é gerado. Os comentários do código não usam "
           "acentuação, por convenção do projeto.</p>"]
    for grupo in ordem:
        if grupo not in grupos:
            continue
        out.append(f"<h2>{html.escape(grupo)}</h2>")
        for rel, texto, n in grupos[grupo]:
            out.append('<div class="arquivo">')
            out.append(f'<h3><code>{html.escape(rel)}</code> <span class="linhas">{n} linhas</span></h3>')
            if texto:
                out.append(f'<pre class="cabecalho">{html.escape(texto)}</pre>')
            else:
                out.append('<p class="sem">(sem comentário de cabeçalho)</p>')
            out.append("</div>")
    return "\n".join(out)


def md_para_html(texto: str, prefixo: str) -> tuple[str, list[tuple[int, str, str]]]:
    conv = markdown.Markdown(
        extensions=["tables", "fenced_code", "sane_lists", "toc"],
        extension_configs={"toc": {"slugify": lambda v, s: prefixo + "-" + re.sub(r"[^a-z0-9]+", "-", v.lower()).strip("-")}},
    )
    corpo = conv.convert(sem_referencias_externas(texto))
    titulos: list[tuple[int, str, str]] = []

    def visitar(tokens: list, nivel: int) -> None:
        for t in tokens:
            titulos.append((t["level"], t["id"], t["name"]))
            visitar(t.get("children", []), nivel + 1)

    visitar(conv.toc_tokens, 1)
    return corpo, titulos


CSS = """
@page { size: A4; margin: 18mm 16mm 18mm 16mm; }
:root { --tinta:#1d2430; --suave:#5b6573; --linha:#d8dde4; --fundo:#f5f7fa; --destaque:#1f5fa8; }
* { box-sizing: border-box; }
body { font-family: "Segoe UI", Calibri, Arial, sans-serif; color: var(--tinta);
       font-size: 10.2pt; line-height: 1.45; margin: 0; }
h1 { font-size: 19pt; color: var(--destaque); border-bottom: 2px solid var(--destaque);
     padding-bottom: 4px; margin-top: 0; page-break-after: avoid; }
h2 { font-size: 14pt; margin-top: 18px; border-bottom: 1px solid var(--linha);
     padding-bottom: 2px; page-break-after: avoid; }
h3 { font-size: 11.5pt; margin-top: 14px; page-break-after: avoid; }
h4 { font-size: 10.5pt; page-break-after: avoid; }
p, li { orphans: 3; widows: 3; }
code { font-family: Consolas, "Cascadia Mono", monospace; font-size: 9pt;
       background: var(--fundo); padding: 0 3px; border-radius: 3px; }
pre { background: var(--fundo); border: 1px solid var(--linha); border-radius: 4px;
      padding: 8px 10px; font-size: 8.4pt; line-height: 1.35; white-space: pre-wrap;
      word-break: break-word; page-break-inside: avoid; }
pre code { background: none; padding: 0; font-size: inherit; }
table { border-collapse: collapse; width: 100%; margin: 8px 0; font-size: 9pt;
        page-break-inside: auto; }
th, td { border: 1px solid var(--linha); padding: 4px 6px; vertical-align: top; text-align: left; }
th { background: var(--fundo); }
tr { page-break-inside: avoid; }
blockquote { border-left: 3px solid var(--destaque); margin: 8px 0; padding: 2px 10px;
             color: var(--suave); }
.parte { page-break-before: always; }
.abertura { page-break-before: always; height: 230mm; display: flex; flex-direction: column;
            justify-content: center; }
.abertura .rotulo { font-size: 13pt; color: var(--suave); letter-spacing: 2px; text-transform: uppercase; }
.abertura .nome { font-size: 30pt; font-weight: 600; color: var(--destaque); margin-top: 6px; }
.capa { height: 250mm; display: flex; flex-direction: column; justify-content: space-between; }
.capa .titulo { font-size: 34pt; font-weight: 700; color: var(--destaque); margin-top: 60mm; }
.capa .sub { font-size: 15pt; color: var(--suave); margin-top: 6px; }
.capa .rodape { font-size: 10pt; color: var(--suave); border-top: 1px solid var(--linha); padding-top: 8px; }
.sumario { page-break-before: always; }
.sumario ul { list-style: none; padding-left: 0; }
.sumario li { margin: 2px 0; }
.sumario .n1 { font-weight: 600; margin-top: 10px; }
.sumario .n2 { padding-left: 14px; }
.sumario .n3 { padding-left: 28px; font-size: 9pt; color: var(--suave); }
.sumario a { color: inherit; text-decoration: none; }
.arquivo { page-break-inside: avoid; margin-bottom: 6px; }
.arquivo h3 { font-size: 10pt; margin: 10px 0 3px 0; }
.linhas { font-weight: normal; color: var(--suave); font-size: 8.5pt; }
pre.cabecalho { font-size: 8pt; }
.sem { color: var(--suave); font-style: italic; }
"""


def main() -> int:
    edge = next((e for e in EDGE if os.path.exists(e)), None)
    if edge is None:
        print("Microsoft Edge nao encontrado; nao da para gerar o PDF.")
        return 1

    commit = subprocess.run(["git", "-C", RAIZ, "log", "--oneline", "-1"],
                            capture_output=True, text=True).stdout.strip()
    hoje = datetime.date.today().strftime("%d/%m/%Y")

    corpos: list[str] = []
    sumario: list[str] = []
    for i, (rotulo, nome, caminho) in enumerate(PARTES, start=1):
        corpo, titulos = md_para_html(ler(caminho), f"p{i}")
        sumario.append(f'<li class="n1">{rotulo} — {html.escape(nome)}</li>')
        for nivel, ident, texto in titulos:
            if 2 <= nivel <= 3:
                sumario.append(f'<li class="n{min(nivel, 3)}"><a href="#{ident}">{texto}</a></li>')
        corpos.append(
            f'<section class="abertura"><div class="rotulo">{rotulo}</div>'
            f'<div class="nome">{html.escape(nome)}</div></section>'
            f'<section class="parte">{corpo}</section>'
        )
    sumario.append('<li class="n1"><a href="#apendice">Apêndice — Índice comentado dos arquivos</a></li>')

    documento = f"""<!doctype html>
<html lang="pt-BR"><head><meta charset="utf-8">
<title>DiskEditor — Estudo interno</title><style>{CSS}</style></head><body>
<section class="capa">
  <div>
    <div class="titulo">DiskEditor</div>
    <div class="sub">Documentação de estudo interno: como o sistema funciona,
    cada módulo e a explicação do código</div>
  </div>
  <div class="rodape">Trabalho Final de Sistemas Operacionais — FURB — 2026/2<br>
  Henrique Fuhrmann · gerado em {hoje} a partir do commit <code>{html.escape(commit)}</code></div>
</section>
<section class="sumario"><h1>Sumário</h1><ul>{''.join(sumario)}</ul></section>
{''.join(corpos)}
<section class="parte">{apendice()}</section>
</body></html>"""

    # O HTML intermediario vai para uma pasta temporaria: nada fica no projeto
    # alem do PDF.
    pasta = tempfile.mkdtemp(prefix="diskeditor-pdf-")
    html_saida = os.path.join(pasta, "estudo.html")
    with open(html_saida, "w", encoding="utf-8") as f:
        f.write(documento)

    url = "file:///" + html_saida.replace("\\", "/")
    r = subprocess.run([edge, "--headless", "--disable-gpu", "--no-pdf-header-footer",
                        f"--print-to-pdf={SAIDA_PDF}", url],
                       capture_output=True, text=True, timeout=300)
    shutil.rmtree(pasta, ignore_errors=True)
    if not os.path.exists(SAIDA_PDF):
        print("o Edge nao gerou o PDF:", r.stdout, r.stderr)
        return 1
    print("PDF gerado:", SAIDA_PDF, f"({os.path.getsize(SAIDA_PDF) // 1024} KiB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

# Interpretador de Comandos POSIX (`myshell`)

> **Instituição:** Universidade Federal do Ceará (UFC) — Campus de Quixadá  
> **Disciplina:** Projeto e Implementação de Sistemas Operacionais (PISO)  
> **Professor:** Prof. Jeandro de Mesquita Bezerra  
> **Autores:**  
> - **Pablo Brandão Passos** (`pablobrandao@alu.ufc.br`)  
> - **Ronald M. Viana Lopes** (`ronaldmatheus0107@alu.ufc.br`)  
> **Repositório:** [https://github.com/PabloBr4ndao/PROJETO-Interpretador-de-Comandos-POSIX](https://github.com/PabloBr4ndao/PROJETO-Interpretador-de-Comandos-POSIX)

---

## Resumo e Contexto do Projeto

O interpretador de comandos (*shell*) é a principal interface textual entre o usuário e o núcleo de um sistema operacional, responsável por ler instruções, interpretá-las, gerenciar a criação e sincronização de processos e configurar fluxos de entrada e saída junto ao sistema de arquivos.

Este projeto consiste no desenvolvimento completo, modelagem arquitetural, validação funcional e avaliação experimental de desempenho de um **interpretador de comandos aderente ao padrão POSIX (`myshell`)**, implementado em linguagem **C** para **Linux (x86_64)**.

O desenvolvimento foi estruturado em duas etapas:
1. **Fase 1 (Protótipo Base):** Laço REPL (*Read-Eval-Print Loop*), execução de comandos externos via `fork()` + `execvp()`, comando embutido `cd` e redirecionamento básico de entrada e saída (`<`, `>`, `>>`).
2. **Fase 2 (Entrega Final):** Encadeamento de múltiplos *pipes* (`|`), execução em segundo plano (`&`), controle completo de *jobs* (`jobs`, `fg`, `bg`), isolamento de grupos de processos no terminal (`setpgid`/`tcsetpgrp`), tratamento assíncrono de sinais (`SIGINT`, `SIGTSTP`, `SIGCHLD`) livre de processos zumbis, edição interativa com histórico via **GNU Readline**, modos não-interativos (*scripts* e `-c`) e avaliação quantitativa comparando `fork/exec` frente a `posix_spawn` contra `dash` e `bash`.

---

## Funcionalidades Implementadas

* **Execução de comandos externos:** Suporte padrão via `fork()` + `execvp()` e variante alternativa compilável com `posix_spawnp()` (`-DUSE_POSIX_SPAWN`) para comparação de latência.
* **Comandos embutidos (*built-ins*):** `cd`, `exit`, `jobs`, `fg` e `bg` executados diretamente no processo pai.
* **Analisador sintático robusto:** Suporte a aspas simples (`'...'`), aspas duplas (`"..."`) e descarte de comentários (`#`).
* **Redirecionamento de E/S:** Entrada padrão (`<`), saída sobrescrevendo (`>`) e saída anexando (`>>`).
* **Pipelines múltiplos (`|`):** Encadeamento arbitrário de até 32 estágios via `pipe()` e `dup2()`, com fechamento rigoroso de descritores para propagação correta de `EOF`.
* **Controle de Jobs e Terminal:** Execução em segundo plano (`&`), suspensão com `Ctrl+Z` (`SIGTSTP`), retomada em primeiro (`fg`) ou segundo plano (`bg`) e isolamento por grupo de processos (`setpgid` + `tcsetpgrp`).
* **Segurança de Sinais e Zero Zumbis:** `Ctrl+C` interrompe apenas o *job* em primeiro plano (nunca o `myshell`), e o tratador `SIGCHLD` realiza coleta não-bloqueante via `waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED)` sobre tabela estática *async-signal-safe* (`Job jobs[64]`).
* **Interface e Modos de Operação:** Prompt interativo com diretório atual e histórico navegável via **GNU Readline**, além de execução em lote (`./myshell script.sh`) e comando único (`./myshell -c "cmd"`).

---

## Pré-requisitos e Compilação

### 1. Instalar dependências (Ubuntu / Lubuntu / Debian)
```bash
sudo apt update
sudo apt install -y git build-essential libreadline-dev hyperfine time
```

### 2. Clonar o repositório e compilar as duas variantes
```bash
git clone [https://github.com/PabloBr4ndao/PROJETO-Interpretador-de-Comandos-POSIX.git](https://github.com/PabloBr4ndao/PROJETO-Interpretador-de-Comandos-POSIX.git)
cd PROJETO-Interpretador-de-Comandos-POSIX

# Versão padrão (fork + execvp)
gcc -O2 -Wall -Wextra shell.c -lreadline -o myshell

# Versão otimizada para comparação (posix_spawn)
gcc -O2 -Wall -Wextra -DUSE_POSIX_SPAWN shell.c -lreadline -o myshell_spawn
```

### 3. Modos de execução
```bash
./myshell                          # Modo interativo (com Readline e histórico)
./myshell script.sh                # Execução de arquivo de script
./myshell -c "ls /usr/bin | wc -l" # Execução direta de comando ou pipeline
```

---

## Roteiro de Testes Funcionais (Demonstração ao Vivo)

Inicie o interpretador no terminal com `./myshell` e execute os blocos abaixo na ordem para demonstrar todas as funcionalidades durante a apresentação.

### 1. Comandos externos, aspas e built-in `cd`
```bash
pwd
echo "Ola mundo POSIX com espacos preservados"
cd /tmp
pwd
cd -
# Ou voltar para a pasta do projeto:
cd ~/Desktop/projeto_shell
```

### 2. Redirecionamento de entrada e saída (`>`, `>>`, `<`)
```bash
echo "primeira linha" > /tmp/demo_shell.txt
echo "segunda linha" >> /tmp/demo_shell.txt
cat < /tmp/demo_shell.txt
wc -l < /tmp/demo_shell.txt
rm -f /tmp/demo_shell.txt
```

### 3. Múltiplos Pipes encadeados (`|`)
```bash
ls /usr/bin | grep sh | sort | head -n 5
printf "banana\nabacaxi\ncaju\nabacaxi\n" | sort | uniq | tr a-z A-Z
```

### 4. Isolamento de `Ctrl+C` (`SIGINT`) — não mata o shell
```bash
sleep 20
```
*Pressione **`Ctrl+C`**: apenas o processo `sleep` é encerrado e o prompt do `myshell` retorna normalmente.*

### 5. Execução em segundo plano (`&`) e Controle de Jobs (`jobs`, `Ctrl+Z`, `bg`, `fg`)
```bash
# Inicia processo em segundo plano e lista na tabela de jobs
sleep 30 &
jobs

# Inicia processo em primeiro plano e suspende com Ctrl+Z
sleep 40
# --> Pressione Ctrl+Z (status muda para Stopped)

# Confere os dois jobs (Running e Stopped)
jobs

# Retoma o job 2 em segundo plano
bg %2
jobs

# Traz o job 2 para primeiro plano e interrompe com Ctrl+C
fg %2
# --> Pressione Ctrl+C
```

### 6. Verificação de ausência de processos zumbis (`SIGCHLD`)
```bash
sleep 1 &
sleep 2
ps aux | grep defunct | grep -v grep
```
*Nenhuma linha deve ser retornada, comprovando a coleta assíncrona sem processos zumbis.*

### 7. Encerramento limpo e histórico
*Use as **setas para cima/baixo** para navegar no histórico do GNU Readline e finalize com:*
```bash
exit 0
```

---

## Demonstração Rápida de Benchmarks (Para o Dia da Apresentação)

Os benchmarks completos do relatório levam ~3 minutos (30 repetições + 1 GiB). Para demonstrar ao vivo em **menos de 25 segundos** na frente da banca, utilize os comandos abaixo fora do `./myshell` (no terminal normal):

### 1. Comparação rápida de criação de processos (`fork/exec` vs `posix_spawn` vs `dash` vs `bash`)
```bash
yes "/bin/true" | head -n 500 > /tmp/demo_spawn.sh

hyperfine --warmup 1 --runs 5 \
  'dash /tmp/demo_spawn.sh' \
  './myshell_spawn /tmp/demo_spawn.sh' \
  './myshell /tmp/demo_spawn.sh' \
  'bash /tmp/demo_spawn.sh'
```
> **O que destacar na apresentação:** `myshell_spawn` empata com o `dash`, superando tanto o `myshell` padrão (`fork/exec`) quanto o `bash`.

### 2. Comparação rápida de vazão em Pipeline de 4 estágios (100 MiB)
```bash
yes "linha de teste para avaliacao de vazao em pipeline posix 1234567890" \
  | head -c 104857600 > /tmp/demo_100mb.txt

hyperfine --warmup 1 --runs 5 \
  'bash -c "cat /tmp/demo_100mb.txt | grep teste | tr a-z A-Z | wc -l"' \
  './myshell -c "cat /tmp/demo_100mb.txt | grep teste | tr a-z A-Z | wc -l"' \
  'dash -c "cat /tmp/demo_100mb.txt | grep teste | tr a-z A-Z | wc -l"'
```
> **O que destacar na apresentação:** Os três interpretadores empatam tecnicamente (~1% de diferença), provando que o `myshell` não cria gargalo no transporte de dados pelo kernel.

### 3. Comparação instantânea de consumo de memória (Max RSS)
```bash
for cmd in "dash" "./myshell" "bash"; do
  printf "%-12s -> " "$cmd"
  /usr/bin/time -v $cmd /tmp/demo_spawn.sh 2>&1 | grep "Maximum resident"
done
rm -f /tmp/demo_spawn.sh /tmp/demo_100mb.txt
```
> **O que destacar na apresentação:** O `myshell` consome cerca de metade da memória residente do `bash` (`~2.1 MB` contra `~3.9 MB`).

---

## Resultados Oficiais e Reprodução Completa

**Ambiente de avaliação:** Linux `7.0.0-30-generic x86_64` (Lubuntu / VirtualBox, 2 vCPUs, 3,8 GiB RAM), `GCC 15.2.0 (-O2)`, `GNU bash 5.3.9`, `dash` e `hyperfine 1.19.0`.

### Experimento A — Criação de 1.000 processos externos (`/bin/true`, 30 repetições)
| Interpretador | Média ± σ (s) | User (s) | Sys (s) | Média/proc (ms) | p99/proc (ms) | Relativo |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `dash` | 2,105 ± 0,091 | 1,058 | 0,949 | 2,105 | 2,473 | 1,00x |
| `myshell_spawn` (`posix_spawn`) | 2,106 ± 0,055 | 1,069 | 0,954 | 2,106 | 2,301 | 1,00x |
| `myshell` (`fork/exec`) | 2,328 ± 0,067 | 1,254 | 0,987 | 2,328 | 2,526 | 1,11x |
| `bash` | 2,385 ± 0,068 | 1,286 | 1,051 | 2,385 | 2,586 | 1,13x |

* **Memória Máxima Residente (Max RSS):** `dash` = **1.884 KiB** | `myshell` = **2.108 KiB** | `bash` = **3.932 KiB** (`myshell` usa **46,4% menos memória** que o `bash`).

### Experimento B — Script misto (400 comandos com redirecionamento, 30 repetições)
| Interpretador | Média ± σ (s) | Mín (s) | Máx (s) | Relativo |
| :--- | :---: | :---: | :---: | :---: |
| `dash` | 2,517 ± 0,191 | 2,375 | 3,380 | 1,00x |
| `myshell` (`fork/exec`) | 2,550 ± 0,045 | 2,484 | 2,655 | 1,01x |
| `bash` | 2,595 ± 0,057 | 2,533 | 2,759 | 1,03x |
| `myshell_spawn` (`posix_spawn`) | 2,930 ± 2,608* | 2,344 | 16,736* | 1,16x |

*\*Mínimo mais rápido da série (2,344 s), com um outlier isolado de escalonamento da VM (16,736 s).*

### Experimento C — Pipeline de 4 estágios sobre 1 GiB (10 repetições)
| Interpretador | Média ± σ (s) | Mín (s) | Máx (s) | Vazão Aprox. | Relativo |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `bash` | 3,248 ± 0,284 | 2,991 | 3,956 | 315,3 MiB/s | 1,00x |
| `myshell` (`fork/exec`) | 3,276 ± 0,152 | 2,989 | 3,569 | 312,6 MiB/s | 1,01x (+0,86%) |
| `dash` | 3,374 ± 0,371 | 3,047 | 4,249 | 303,5 MiB/s | 1,04x |

### Comandos para reproduzir a bateria completa do relatório
```bash
# Experimento A (1.000 spawns)
hyperfine --warmup 3 --runs 30 \
  './myshell benchmarks/bench_spawn.sh' \
  './myshell_spawn benchmarks/bench_spawn.sh' \
  'dash benchmarks/bench_spawn.sh' \
  'bash benchmarks/bench_spawn.sh'

# Experimento B (400 comandos mistos)
hyperfine --warmup 3 --runs 30 \
  './myshell benchmarks/bench_script.sh' \
  './myshell_spawn benchmarks/bench_script.sh' \
  'dash benchmarks/bench_script.sh' \
  'bash benchmarks/bench_script.sh'

# Experimento C (Pipeline 1 GiB)
yes "linha de teste para avaliacao de vazao em pipeline posix 1234567890" \
  | head -c 1073741824 > /tmp/dados_1gb.txt
hyperfine --warmup 1 --runs 10 \
  './myshell -c "cat /tmp/dados_1gb.txt | grep teste | tr a-z A-Z | wc -l"' \
  'dash -c "cat /tmp/dados_1gb.txt | grep teste | tr a-z A-Z | wc -l"' \
  'bash -c "cat /tmp/dados_1gb.txt | grep teste | tr a-z A-Z | wc -l"'
rm -f /tmp/dados_1gb.txt /tmp/bench_out.txt
```

---

## Estrutura do Repositório

```text
PROJETO-Interpretador-de-Comandos-POSIX/projeto_shell/
├── shell.c                     # Código-fonte completo do interpretador POSIX

└── benchmarks/
    ├── bench_spawn.sh          # Carga de trabalho do Experimento A (1.000x /bin/true)
    ├── bench_script.sh         # Carga de trabalho do Experimento B (400 comandos mistos)
    ├── res_criacao.md          # Tabela exportada pelo hyperfine (Experimento A)
    ├── res_criacao.json        # Dados brutos estatísticos (Experimento A)
    ├── res_script.md           # Tabela exportada pelo hyperfine (Experimento B)
    └── res_script.json         # Dados brutos estatísticos (Experimento B)
```
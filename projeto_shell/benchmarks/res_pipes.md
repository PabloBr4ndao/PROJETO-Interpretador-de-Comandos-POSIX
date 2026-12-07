| Command | Mean [s] | Min [s] | Max [s] | Relative |
|:---|---:|---:|---:|---:|
| `./myshell -c "cat /tmp/dados_1gb.txt \| grep teste \| tr a-z A-Z \| wc -l"` | 3.276 ± 0.152 | 2.989 | 3.569 | 1.01 ± 0.10 |
| `dash -c "cat /tmp/dados_1gb.txt \| grep teste \| tr a-z A-Z \| wc -l"` | 3.374 ± 0.371 | 3.047 | 4.249 | 1.04 ± 0.15 |
| `bash -c "cat /tmp/dados_1gb.txt \| grep teste \| tr a-z A-Z \| wc -l"` | 3.248 ± 0.284 | 2.991 | 3.956 | 1.00 |

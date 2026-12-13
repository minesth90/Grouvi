# Atualizações do Grouvi (Windows + Linux)

## Como lançar uma versão (para você, desenvolvedor)
1. Altere o código (uma só base: `src/core/` é comum; `src/platform/` só tem o que é de cada sistema).
2. Aumente `GRV_VERSION` em `src/core/version.h` (ex.: `0.2.1`) e faça commit.
3. Crie a tag e envie: `git tag v0.2.1 && git push --tags`.
4. O workflow `.github/workflows/release.yml` compila Windows e Linux, roda os testes, assina o manifesto e publica a versão.
   Windows e Linux sempre saem **juntos, na mesma versão**: se um dos dois falhar, nada é publicado.

## Configuração única (faça uma vez)
- Coloque o projeto num repositório do GitHub **público** (ou ao menos com Releases públicas: os clientes baixam sem login).
  O workflow já usa o endereço do seu repositório automaticamente; nada a editar.
- Chave de assinatura: o arquivo `updater-private.pem` (entregue separado, FORA do código) é a chave **privada**.
  Crie o segredo `GRV_UPDATE_KEY` em *Settings → Secrets and variables → Actions* com o conteúdo inteiro do .pem,
  guarde uma cópia em local seguro e **nunca** a coloque no repositório. A chave pública já está em `version.h`.
  Para gerar outro par: `tools/gen-keys.sh` e troque `GRV_UPDATE_PUBKEY_HEX`. Atenção: instalações já distribuídas só aceitam
  atualizações assinadas pela chave pública com que foram compiladas; trocar a chave exige reinstalação manual dos usuários.

## Como o usuário recebe
- Ao abrir (e depois a cada 6 h com o programa aberto), o Grouvi consulta `manifest.txt` + `manifest.txt.sig` na última release.
- Valida a assinatura Ed25519 (chave embutida), só aceita versão **maior** (sem downgrade), baixa o arquivo da sua plataforma,
  confere tamanho e SHA-256, executa `novo --version` para ver se roda e só então troca o executável (guarda o antigo como `.old`
  e apaga na próxima abertura). Se qualquer etapa falhar, o programa atual continua intacto.
- Configurações e dados (`config.ini`: `%APPDATA%\Grouvi` no Windows, `~/.config/grouvi` no Linux) ficam fora do executável
  e não são tocados. Chaves novas de configuração assumem um padrão quando faltam; arquivos antigos continuam válidos.
- A nova versão passa a valer ao reabrir o Grouvi (o programa avisa na tela de configurações/tela inicial e por notificação).
- Em *Configurações → Módulos → Atualizar automaticamente*: ligado = instala sozinho; desligado = só avisa que há versão nova.
- Requisitos: Windows usa o WinHTTP do sistema (nada a instalar). Linux usa `curl` ou `wget` (um dos dois já vem na maioria das distros).
  O executável precisa estar numa pasta onde o usuário tem permissão de escrita (se não tiver, o app avisa e segue funcionando).

## Instalações antigas (importante)
Os executáveis que você já distribuiu (Grouvi.exe e Grouvi-linux v0.1, sem atualizador) **não têm como se atualizar sozinhos**:
não existe código nelas para isso. Cada usuário precisa substituir o arquivo **uma única vez** pela v0.2.0 (ou mais nova).
As configurações dele são mantidas (mesmo `config.ini`). Dessa v0.2.0 em diante, tudo chega automaticamente, para Windows e Linux.

## Testes
- `ctest --test-dir build` (Linux): testes do núcleo e do atualizador (servidor HTTP local, assinatura falsa, binário adulterado,
  binário quebrado, sem downgrade, servidor fora do ar).
- Windows: o CI roda `Grouvi.exe --version` (exit 0) antes de publicar.

## Compatibilidade de rede entre versões
A v0.3.0 acrescentou dois quadros ao protocolo (batimento e retomada) e um byte opcional no fim do "Welcome". Hosts e clientes antigos
simplesmente ignoram o que não conhecem: cliente novo com host antigo não usa batimento nem retomada (entra de novo normalmente se cair);
cliente antigo num host novo é tratado como antes (removido ao fechar a conexão, sem prazo de silêncio). Misturar versões na mesma sala funciona.

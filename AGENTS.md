# AGENTS.md — regras para agentes (OpenCode etc.) no repositório QNesto

## Visão geral

QNesto é um **framework de aplicação** em C++26: a casca (shell + bus +
plugin loader) é o produto; funcionalidades vêm de plugins. A comunicação
entre plugins passa exclusivamente pelo **loomchannel** (bus único) e pelas
**superfícies do shell** (`ShellInterface`). Plugins nunca chamam outros
plugins diretamente.

## Regras inegociáveis

1. **Plugins não se chamam.** Toda comunicação assíncrona é via canal
   (`host->bus()->subscribe` / `ensure_channel()->set_content`). Superfícies
   de UI (status, abas, diálogos) vão pelo `ShellInterface`, nunca por canal.
2. **O plugin é dono do seu widget.** O shell acomoda (`addTopComponent`,
   `addBottomWidget`, etc.) mas **nunca deleta** um widget que não criou.
   Fechar uma aba remove da superfície e emite `tabClosed(QWidget*)`; o
   plugin decide se deleta (libera) ou mantém (reuso).
3. **Ponteiros para widgets em controllers devem ser `QPointer<QWidget>`**,
   para evitar dangling se o widget for destruído.
4. **Conexões são RAII.** `Connection` descartada se desconecta imediatamente.
   Armazene em `unique_ptr<Connection>` ou `vector<Connection>` por toda a
   vida da subscrição.
5. **Daemons liberam recursos no stop.** O host chama `stopAll()` em ordem
   reversa de prioridade no shutdown.
6. **Inglês** em toda UI, identificadores, comentários, nomes de plugins e
   documentação.
7. **Sem hacks**: design profissional, amplamente aceito.
8. **Build verde antes de commit.** `make` (host) + `plugins/build.sh` +
   `--check-plugins` exit 0.

## Contratos congelados

- **Plugin IID**: `dev.qnesto.QNesto.Plugin/1.0` (em `sdk/qnesto_version.h`).
  Bump do sufixo em mudança breaking das vtables de `PluginInterface`,
  `TopComponentInterface` ou `DaemonInterface`.
- **Canais**: nomes em `sdk/qnesto_contract.h` (bus) e `sdk/qnesto_shell.h`
  (shell). Não renomear canais existentes sem decisão explícita.
- **Áreas (slots)**: `left`, `center`, `right`, `bottom`, `menu`. A área
  `center` é um `QTabWidget` (abas, sem split).
- **Anotações C++26**: `MenuAction`, `TopComponent`, `Daemon`, `DaemonStop`
  (em `sdk/qnesto_menu.h`, `sdk/qnesto_topcomponent.h`, `sdk/qnesto_daemon.h`).

## Estrutura

```
qnesto/
  src/
    main.cpp, main_window.h/.cpp     # shell (MainApplicationWindow)
    sdk/                             # contrato (header-only)
      qnesto_contract.h              # bus, shell, species interfaces
      qnesto_plugin.h                # PluginInterface + Q_DECLARE_INTERFACE
      qnesto_version.h               # versão + IID
      qnesto_menu.h                  # MenuAction + MenuRegistry (reflexão)
      qnesto_topcomponent.h           # TopComponent + register_top_components
      qnesto_daemon.h                # Daemon/DaemonStop + DaemonRegistry
      qnesto_reflect.h               # helpers genéricos de reflexão (de annotations.hpp)
    host/
      host_api.h/.cpp                # HostKernel (bus + shell)
      plugin_loader.h/.cpp           # descoberta de plugins
      plugin_manager.h/.cpp          # validação + lifecycle
  plugins/
    plugins.pro                    # subdirs
    build.sh                       # qmake + make
    <plugin>/
      <plugin>.pro, <plugin>.cpp, <plugin>.json
      <plugin>_controller.h/.cpp    # (opcional) factory moc-clean para anotações
  external/loomchannel/            # submodule
```

## Como criar um plugin

1. Crie `plugins/<nome>/` com `<nome>.pro`, `<nome>.cpp`, `<nome>.json`.
2. Registre em `plugins/plugins.pro` (`SUBDIRS += <nome>`).
3. O `.pro` deve ter `QMAKE_CXXFLAGS += -std=c++26 -freflection` e
   `INCLUDEPATH += ../../src`.
4. O plugin root é `Q_OBJECT` com `Q_PLUGIN_METADATA(IID QNESTO_PLUGIN_IID ...)`.
5. Anotações C++26 vão em um `.cpp` **sem** `Q_OBJECT` (moc não parseia
   `[[=...]]`), acessado via factory opaca (ver `menubar_controller.cpp`).

### Padrão de plugin anotado

```cpp
// controller (sem Q_OBJECT)
struct Controller {
    HostContext* host = nullptr;
    [[=TopComponent{"center", "My Panel", caps::Closeable}]]
    QWidget* create() { return new QWidget; }

    [[=MenuAction{"tools", "&Tools", "", 5}]]
    void menuTools() {}

    [[=Daemon{"mydaemon", 0}]]
    void start() { /* ... */ }

    [[=DaemonStop{"mydaemon"}]]
    void stop() { /* libera recursos */ }
};

// plugin root (Q_OBJECT)
class MyPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QNESTO_PLUGIN_IID FILE "myplugin.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
            host->shell()->menuRegistry().registrar(controller_);
            register_top_components(controller_, host);
            register_daemons(controller_, host, host->shell()->daemonRegistry());
        }
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
```

## Build

```bash
cd qnesto
mkdir -p build && cd build && qmake6 ../qnesto.pro && make -j$(nproc)
cd ../plugins && ./build.sh
```

Requer Qt 6.12+, GCC 16+ com `-freflection`.

## Run

```bash
./build/qnesto [--plugins-dir DIR] [--check-plugins] [screenshot.png]
```

Descoberta de plugins: `plugins/` ao lado do executável, `--plugins-dir`/
`--plugin-dir`, XDG data dirs.

## Validação

- `--check-plugins`: cataloga plugins e problemas (exit 1 se houver).
- `make test` (se existir) antes de commit.
- Nunca screenshots para validação visual (regra do mantenedor): pedir ao
  humano avaliar.

## Regras de estilo

- C++26 com `-freflection` para código anotado; C++17 mínimo para o resto.
- Inglês em UI, identificadores, comentários, nomes de plugins e docs.
- Sem hacks; design profissional e amplamente aceito.
- Comentários/decisões em pt-BR estilo mantenedor são aceitáveis em docs,
  mas código em inglês.

## Notas

- A pasta `plugins_old/` do Haylang Studio contém plugins de referência
  (QML, mapas, etc.) que podem ser importados para o QNesto seguindo o
  padrão de anotações.
- O Qt Creator pode reclamar de diagnósticos em código com reflexão
  (clangd não suporta `-freflection` totalmente). A compilação com GCC
  é a fonte de verdade.
EOF
echo done
// Versão do Diguin. Vale para o programa, para o .exe e para o atualizador.
// Quem muda isto é o publicar.cmd, na hora de lançar uma versão nova.
#define DIGUIN_MAJOR 2
#define DIGUIN_MINOR 1
#define DIGUIN_PATCH 5

#define DIGUIN_STR2(x) #x
#define DIGUIN_STR(x) DIGUIN_STR2(x)
#define DIGUIN_VERSION DIGUIN_STR(DIGUIN_MAJOR) "." DIGUIN_STR(DIGUIN_MINOR) "." DIGUIN_STR(DIGUIN_PATCH)

// De onde vêm as versões novas (as "Releases" do repositório).
#define DIGUIN_REPO "DigolaZattera/diguin-desktop"

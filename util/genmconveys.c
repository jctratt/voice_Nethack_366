/* genmconveys.c -- one-off/occasionally-rerun generator, NOT part of the
 * normal build. Walks mons[] and, for every monster, derives a
 * comprehensive description of what eating its corpse does -- resistances
 * conferred, hazards (poison/acid/stoning/instadeath/slime), and the
 * hardcoded per-monster special cases in src/eat.c (nurse healing, newt
 * energy, wraith XP, quantum mechanic speed toggle, stalker invisibility,
 * mimic transformation, disenchanter attrcurse, mind flayer Int gain,
 * lycanthropy transmission, telepathy) -- using the exact same predicate
 * macros the game itself uses (mondata.h), so the output can't drift from
 * actual game behavior.
 *
 * Build (from the repo root, or from util/):
 *   cc -I../include -DNOTPARMDECL -o genmconveys genmconveys.c ../src/monst.o
 * Run:
 *   ./genmconveys > ../include/mconveys.h
 *
 * See the "Phase 2" section of the plan this was built from for the full
 * mechanics inventory and reasoning.
 */
#include "config.h"
#include "permonst.h"
#include "monsym.h"
#include "pm.h"
#include "mondata.h"
#include "prop.h"
#include <stdio.h>
#include <string.h>

/* eat.c has these two as local macros (not exported to any header); it's
   simpler and safer to duplicate the two one-liners here than to try to
   standalone-include eat.c itself */
#define flesh_petrifies(pm) (touch_petrifies(pm) || (pm) == &mons[PM_MEDUSA])
#define nonrotting_corpse(mnum) \
    ((mnum) == PM_LIZARD || (mnum) == PM_LICHEN || is_rider(&mons[mnum]))

#define MIN(a, b) ((a) < (b) ? (a) : (b))

/* Read-only re-derivation of the odds that eating ptr's corpse actually
 * grants a given intrinsic -- NOT a copy of any stored data, but the same
 * arithmetic eat.c performs with real dice. Two things determine it:
 *
 *   1. eatcorpse() (src/eat.c, "possibly convey an intrinsic") picks ONE
 *      candidate uniformly at random from every intrinsic (including giant
 *      Strength) that corpse could possibly give -- a 1/N chance, where N
 *      is the count of eligible candidates. That count is reconstructed
 *      here from ptr->mconveys bits plus can_teleport()/control_teleport()/
 *      telepathic()/is_giant(), the same predicates intrinsic_possible()
 *      (STATIC_OVL in eat.c, not exported) switches on.
 *   2. givit() (src/eat.c) then fails unless ptr->mlevel > rn2(chance), i.e.
 *      succeeds with probability min(mlevel, chance) / chance. chance is 15
 *      for resistances and any unlisted type, 10 for TELEPORT, 12 for
 *      TELEPORT_CONTROL, 1 for TELEPAT -- except POISON_RES on killer bee
 *      or scorpion, which has its own 1-in-4 sub-roll to an easier chance
 *      of 1 (else the normal 15).
 *
 * This duplicates that chance table and the bee/scorpion special case by
 * hand (same tradeoff as the two macros above -- eat.c's versions perform
 * real rolls/side effects and can't be reused for a dry-run computation).
 * If it ever drifts from eat.c, this is the function to fix.
 */
static int
candidate_count(const struct permonst *ptr)
{
    int n = 0;

    if (ptr->mconveys & MR_FIRE)
        n++;
    if (ptr->mconveys & MR_COLD)
        n++;
    if (ptr->mconveys & MR_SLEEP)
        n++;
    if (ptr->mconveys & MR_DISINT)
        n++;
    if (ptr->mconveys & MR_ELEC)
        n++;
    if (ptr->mconveys & MR_POISON)
        n++;
    if (can_teleport(ptr))
        n++;
    if (control_teleport(ptr))
        n++;
    if (telepathic(ptr))
        n++;
    if (is_giant(ptr))
        n++;
    return n;
}

static int
intrinsic_pct(int type, const struct permonst *ptr, int n)
{
    double p_level, pct;
    int chance;

    if (n <= 0)
        return 0;

    if (type == POISON_RES
        && (ptr == &mons[PM_KILLER_BEE] || ptr == &mons[PM_SCORPION])) {
        p_level = 0.25 * ((double) MIN((int) ptr->mlevel, 1) / 1.0)
                  + 0.75 * ((double) MIN((int) ptr->mlevel, 15) / 15.0);
    } else {
        chance = (type == TELEPORT) ? 10
                 : (type == TELEPORT_CONTROL) ? 12
                   : (type == TELEPAT) ? 1
                     : 15; /* resistances, POISON_RES default */
        p_level = (double) MIN((int) ptr->mlevel, chance) / (double) chance;
    }
    pct = (100.0 / (double) n) * p_level;
    return (int) (pct + 0.5);
}

/* giant Strength has no die roll of its own: once picked as the corpse's
 * sole candidate it still needs a coinflip (eatcorpse()'s
 * "if (conveys_STR && count == 1 && !rn2(2))" cancels the pick); as one
 * candidate among several it always succeeds once picked */
static int
strength_pct(int n)
{
    if (n <= 0)
        return 0;
    return (int) ((100.0 / (double) n) * (n == 1 ? 0.5 : 1.0) + 0.5);
}

static char buf[4096];

static void
add(const char *frag)
{
    if (buf[0])
        strcat(buf, "; ");
    strcat(buf, frag);
}

static void
cescape(const char *in, char *out)
{
    for (; *in; in++) {
        if (*in == '"' || *in == '\\')
            *out++ = '\\';
        *out++ = *in;
    }
    *out = '\0';
}

int
main()
{
    int i, j;
    char escbuf[8192];

    printf("/* GENERATED FILE - regenerate via util/genmconveys.c.\n");
    printf("   Do not hand-edit. */\n");
    printf("#ifndef MCONVEYS_H\n#define MCONVEYS_H\n\n");
    printf("struct mconveys_entry {\n");
    printf("    const char *name;   /* matches mons[].mname, lowercase */\n");
    printf("    const char *text;   /* what eating this corpse does */\n");
    printf("};\n\n");
    printf("static const struct mconveys_entry mconveys_table[] = {\n");

    for (i = LOW_PM; i < NUMMONS; i++) {
        struct permonst *ptr = &mons[i];
        char namebuf[BUFSZ];
        int k;

        buf[0] = '\0';

        /* G_NOCORPSE monsters (elemental spheres, most zombies/puddings,
           &c.) never leave a corpse at all, so nothing below applies --
           there's nothing to eat in the first place */
        if (ptr->geno & G_NOCORPSE) {
            strcpy(buf, "leaves no corpse (nothing to eat)");
            goto have_text;
        }

        /* --- severe / instant hazards first --- */
        if (i == PM_DEATH || i == PM_FAMINE || i == PM_PESTILENCE)
            add("instant death (do not eat)");
        if (flesh_petrifies(ptr))
            add("instant stoning unless stoning-resistant");
        if (i == PM_GREEN_SLIME)
            add("turns you into green slime unless slime-proof");

        /* --- resistance conferred --- */
        {
            char rbuf[400];
            char frag[64];
            int n = candidate_count(ptr);

            rbuf[0] = '\0';
            if (ptr->mconveys & MR_FIRE) {
                sprintf(frag, "fire resistance (%d%%)",
                        intrinsic_pct(FIRE_RES, ptr, n));
                strcat(rbuf, rbuf[0] ? ", " : "");
                strcat(rbuf, frag);
            }
            if (ptr->mconveys & MR_COLD) {
                sprintf(frag, "cold resistance (%d%%)",
                        intrinsic_pct(COLD_RES, ptr, n));
                strcat(rbuf, rbuf[0] ? ", " : "");
                strcat(rbuf, frag);
            }
            if (ptr->mconveys & MR_SLEEP) {
                sprintf(frag, "sleep resistance (%d%%)",
                        intrinsic_pct(SLEEP_RES, ptr, n));
                strcat(rbuf, rbuf[0] ? ", " : "");
                strcat(rbuf, frag);
            }
            if (ptr->mconveys & MR_DISINT) {
                sprintf(frag, "disintegration resistance (%d%%)",
                        intrinsic_pct(DISINT_RES, ptr, n));
                strcat(rbuf, rbuf[0] ? ", " : "");
                strcat(rbuf, frag);
            }
            if (ptr->mconveys & MR_ELEC) {
                sprintf(frag, "shock resistance (%d%%)",
                        intrinsic_pct(SHOCK_RES, ptr, n));
                strcat(rbuf, rbuf[0] ? ", " : "");
                strcat(rbuf, frag);
            }
            if (ptr->mconveys & MR_POISON) {
                sprintf(frag, "poison resistance (%d%%)",
                        intrinsic_pct(POISON_RES, ptr, n));
                strcat(rbuf, rbuf[0] ? ", " : "");
                strcat(rbuf, frag);
            }
            if (rbuf[0]) {
                char withpfx[500];
                sprintf(withpfx, "may confer %s", rbuf);
                add(withpfx);
            }
            if (telepathic(ptr)) {
                int tpct = intrinsic_pct(TELEPAT, ptr, n);

                /* mind flayers roll a separate 50% Int-gain check first
                   (src/eat.c PM_MIND_FLAYER case) and only reach the
                   telepathy roll -- at its normal 100% (N=1, chance=1) --
                   on the other half of the time, so halve it here */
                if (i == PM_MIND_FLAYER || i == PM_MASTER_MIND_FLAYER)
                    tpct = (tpct + 1) / 2;
                sprintf(frag, "may confer telepathy (%d%%)", tpct);
                add(frag);
            }
            if (can_teleport(ptr)) {
                sprintf(frag, "may confer teleportitis (%d%%)",
                        intrinsic_pct(TELEPORT, ptr, n));
                add(frag);
            }
            if (control_teleport(ptr)) {
                sprintf(frag, "may confer teleport control (%d%%)",
                        intrinsic_pct(TELEPORT_CONTROL, ptr, n));
                add(frag);
            }
            if (is_giant(ptr)) {
                sprintf(frag, "may confer strength gain (%d%%)",
                        strength_pct(n));
                add(frag);
            }
        }

        /* --- unique per-monster special cases --- */
        if (i == PM_NURSE)
            add("fully heals you and cures blindness");
        if (i == PM_NEWT)
            add("may restore a small amount of energy");
        if (i == PM_WRAITH)
            add("grants an experience level");
        if (i == PM_QUANTUM_MECHANIC)
            add("randomly toggles intrinsic speed (faster or slower)");
        if (i == PM_STALKER)
            add("grants temporary invisibility (permanent invisibility and "
                "see invisible if already invisible)");
        if (i == PM_SMALL_MIMIC || i == PM_LARGE_MIMIC || i == PM_GIANT_MIMIC)
            add("risk of turning into a mimic");
        if (i == PM_DISENCHANTER)
            add("risk of an attribute curse");
        if (i == PM_MIND_FLAYER || i == PM_MASTER_MIND_FLAYER)
            add("may raise Intelligence (50%, otherwise as telepathy)");
        if (i == PM_HUMAN_WERERAT || i == PM_HUMAN_WEREJACKAL
            || i == PM_HUMAN_WEREWOLF)
            add("risk of lycanthropy");

        /* --- eating hazards --- */
        if (poisonous(ptr))
            add("poisonous to eat");
        if (acidic(ptr))
            add("acidic to eat");

        /* --- conditional notes --- */
        if (i == PM_LIZARD || acidic(ptr))
            add("cures stoning if eaten while petrifying");
        if (ptr->mflags2 & (M2_HUMAN | M2_ELF | M2_DWARF | M2_GNOME | M2_ORC)) {
            const char *race = (ptr->mflags2 & M2_HUMAN) ? "Human"
                              : (ptr->mflags2 & M2_ELF) ? "Elven"
                              : (ptr->mflags2 & M2_DWARF) ? "Dwarven"
                              : (ptr->mflags2 & M2_GNOME) ? "Gnomish"
                              : "Orcish";
            char cbuf[64];
            sprintf(cbuf, "counts as cannibalism for %s characters", race);
            add(cbuf);
        }
        if (nonrotting_corpse(i))
            add("never rots");

        /* --- stun / hallucination on eating --- */
        if (i == PM_STALKER || i == PM_YELLOW_LIGHT || i == PM_GIANT_BAT
            || i == PM_BAT)
            add("causes stunning");
        if (i == PM_LIZARD)
            add("cures stunning and confusion");
        {
            int halu = (i == PM_VIOLET_FUNGUS);
            for (k = 0; k < NATTK && !halu; k++)
                if (ptr->mattk[k].adtyp == AD_STUN
                    || ptr->mattk[k].adtyp == AD_HALU)
                    halu = 1;
            if (halu)
                add("causes hallucination");
        }

        if (!buf[0])
            strcpy(buf, "none");

    have_text:

        /* lowercase, trimmed name -- matches mons[].mname format already
           (all-lowercase in this fork's monst.c) */
        strcpy(namebuf, ptr->mname);
        for (j = 0; namebuf[j]; j++)
            if (namebuf[j] >= 'A' && namebuf[j] <= 'Z')
                namebuf[j] += 'a' - 'A';

        cescape(namebuf, escbuf);
        printf("    { \"%s\", ", escbuf);
        cescape(buf, escbuf);
        printf("\"%s\" },\n", escbuf);
    }

    printf("    { (const char *) 0, (const char *) 0 } /* sentinel */\n");
    printf("};\n\n");
    printf("/* %d entries */\n\n", NUMMONS - LOW_PM);
    printf("#endif /* MCONVEYS_H */\n");
    return 0;
}

<?php
// Copy to  <monzero-private>/airdrop-config.php  on the web server and edit.
// Model: each task pays a fixed amount of XMZ (harder tasks pay more); a participant can earn
// at most 'per_person_cap' XMZ from tasks, plus up to 'referral_cap' from referrals and the invite
// bonus ('promo_bonus_pct' of their tasks). The 'pool_xmz' budget is funded by the mining pool's 1% fee and
// renewed by the 15-minute tick from monzero-eu (utils/website/deploy-airdrop-tick.sh), which also
// counts mining days. If earnings ever exceed the budget, registrations close and the payout CSV is
// scaled down to fit. Pay at the end with utils/website/airdrop_payout.py.
// The campaign only opens with enabled = true, pool_xmz > 0 AND a real ends_at.
return [
    'enabled'        => false,            // set true to open the airdrop
    'pool_xmz'       => 8000,             // base budget for this round (from the pool fee)
    'per_person_cap' => 25,               // most XMZ one participant can earn from TASKS (they sum to this)
    'referral_cap'   => 12.5,              // max XMZ one participant can earn from referrals (separate track)
    'admin_reward_xmz' => 0.25,           // XMZ paid to a moderator for each confirmed (approved) submission
    'auto_renew'     => true,             // budget = max(pool_xmz, committed + topup_buffer), never above the fee collected
    'topup_buffer'   => 1000,             // headroom kept above what is already committed
    'mining_days_required' => 7,          // distinct days a miner must be active to earn the mining reward
    'one_per_person' => true,             // one entry per device/network; later duplicates are auto-disqualified (owner can reinstate)
    'max_new_per_day' => 5,               // new entries one network may make per day (0 = no limit); a shared home is fine
    'max_per_ip'     => 3,                // only used when one_per_person is false                // max airdrop entries per IP (0 = no limit). Lenient for shared NAT.
    'trusted_proxies' => [],              // e.g. ['173.245.48.0/20'] if a CDN sets CF-Connecting-IP / X-Real-IP
    'starts_at'      => 0,                // unix time, 0 = now
    'ends_at'        => 1801439999,       // REQUIRED unix end time (closed while 0). 1801439999 = 2027-01-31 23:59:59 UTC
    'admin_token'    => '',               // optional master key; "Sign in with a key" on /airdrop/admin.php; never put it in an address
    // Moderators sign in at /airdrop/admin.php with their XMZ address + Telegram handle +
    // password + PIN (all four must match). Approvals are credited to them and paid to 'address'.
    // password/pin may be plaintext here (this file is private, mode 600) or bcrypt hashes
    // (php -r "echo password_hash('secret', PASSWORD_DEFAULT);").
    'admins' => [
        // ['name' => 'alice', 'address' => 'FW6V...alice', 'telegram' => '@alice', 'password' => 'change-me', 'pin' => '1234'],
        // ['name' => 'bob',   'address' => 'FW6V...bob',   'telegram' => '@bob',   'password' => 'change-me', 'pin' => '5678'],
    ],
    // XMZ each task pays (harder = more). Core tasks sum to 22.5 (cap 25). Referrals are a separate
    // track: referral XMZ per verified referral, up to referral_cap.
    'rewards'        => [
        'wallet' => 1, 'telegram' => 1, 'mining' => 6,
        'forum_post' => 2.5, 'forum_active' => 5, 'run_node' => 4,
        'share_x' => 1.5, 'share_instagram' => 1.5, 'referral' => 0.5,
    ],
    'x'         => 'MonzeroXMZ',
    'instagram' => 'monzeroxmz',
    'telegram'  => '@MonzeroOfficial',
];

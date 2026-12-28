<?php

/**
 * @file
 * Drush hooks for the Hosting site module.
 */

/**
 * Implements hook_hosting_TASK_OBJECT_context_options().
 */
function hosting_hosting_site_context_options(&$task) {
  $task->context_options['db_server'] = hosting_context_name($task->ref->db_server);
  $task->context_options['platform'] = hosting_context_name($task->ref->platform);

  $task->context_options['uri'] = hosting_site_get_domain($task->ref->title);
  $task->context_options['language'] = $task->ref->site_language;

  $profile = node_load($task->ref->profile);
  if (!empty($profile->short_name)) {
    $task->context_options['profile'] = $profile->short_name;
  }

  $client = node_load($task->ref->client);
  $user = user_load($task->uid);
  if ($task->task_type != 'import' && $task->task_type != 'delete' && $task->task_type != 'verify') {
    $task->options['client_email'] = $user->mail;
  }
  $task->context_options['client_name'] = $client->uname;

  // Set "install_method" property, only if there is one present on the site node.
  // "profile" is used by default, we don't have to set it here.
  if (isset($task->ref->install_method) && !empty($task->ref->install_method)) {
    $task->context_options['install_method'] = $task->ref->install_method;
  }
}

/**
 * Implements hook_drush_context_import().
 */
function hosting_site_drush_context_import($context, &$node) {
  if ($context->type == 'site') {
    if (!isset($node->title)) {
      $node->title = hosting_site_get_domain($context->uri); // force lowercase for existing uri
    }
    $node->site_language = $context->language;
    $node->cron_key = $context->cron_key;
    $node->db_server = hosting_context_nid($context->db_server->name);
    $node->platform = hosting_context_nid($context->platform->name);

    // TODO: abstract this to remove duplication with import post hooks.
    $profile = hosting_package_instance_load(array(
      'i.rid' => $node->platform,
      'p.short_name' => $context->profile,
      'platform_own' => TRUE,
    ));

    if (!$profile) {
      // For D6 to D7 upgrades, try changing default to standard.
      if (!empty($context->profile) && $context->profile == 'default') {
        $profile = hosting_package_instance_load(array(
          'i.rid' => $node->platform,
          'p.short_name' => 'standard',
          'platform_own' => TRUE,
        ));
        if ($profile) {
           drush_log(dt("Could not find the Profile !profile for Platfrom ID !platform, substituted standard", array('!profile' => $context->profile, '!platform' => $node->platform)), 'warning');
        }
      }
    }

    if ($profile) {
      $node->profile = $profile->package_id;
    }
    else {
      // The platform's packages are registered by its verify, which a new
      // instance queues beside its hostmaster site's import; the runner can
      // take the import first. A site node already recording the profile the
      // context names keeps it. Anything else is an error, and the node keeps
      // what it records: its profile column takes no empty value.
      $recorded = empty($node->profile) ? FALSE : node_load($node->profile);
      if ($recorded && $recorded->type == 'package'
        && isset($recorded->package_type) && $recorded->package_type == 'profile'
        && isset($recorded->short_name) && $recorded->short_name === $context->profile) {
        drush_log(dt("The Profile !profile is not registered for Platfrom ID !platform yet; the site keeps its recorded profile", array('!profile' => $context->profile, '!platform' => $node->platform)), 'notice');
      }
      else {
        drush_set_error("HOSTING_SITE_IMPORT_ERROR", dt("Could not find the Profile !profile for Platfrom ID !platform", array('!profile' => $context->profile, '!platform' => $node->platform)));
      }
    }

    $client = node_load(hosting_get_default_client());
    if ($context->client_name) {
      $client = hosting_import_client($context->client_name);
    }
    $node->client = $client->nid;

    // An imported site the backend already reports as installed + enabled should
    // land ENABLED, not the default QUEUED. QUEUED reads as "awaiting install"
    // in the UI and hides the clone/backup/migrate task actions, so a perfectly
    // good imported site looks unusable until manually enabled. Only promote a
    // site the context confirms is enabled; leave anything else at its default.
    if (!empty($context->site_enabled) || drush_get_option('installed')) {
      $node->site_status = HOSTING_SITE_ENABLED;
    }
  }

}

/**
 * Map values of site node into command line arguments
 */
function drush_hosting_site_pre_hosting_task($task) {
  $task = &drush_get_context('HOSTING_TASK');

  if ($task->task_type == 'import') {
    // Asked now: the backend runs a waiting Verify within the Import.
    $task->ref_edited = (bool) hosting_task_queued_nid($task->rid, 'verify');
  }

  if ($task->task_type == 'restore') {
    if (!hosting_site_task_backups_are_own($task->rid, 'restore', $task->task_args)) {
      return drush_set_error('HOSTING_BACKUP_NOT_OF_SITE', dt('The backup this task names is not a backup of this site: nothing was restored.'));
    }
    $backup = hosting_site_get_backup($task->task_args['bid']);
    $task->args[1] = $backup['filename'];
  }

  if ($task->task_type == 'backup-delete') {
    $named = array_filter($task->task_args);
    $own = hosting_site_own_backups($task->rid, $named);
    foreach (array_diff_key($named, $own) as $bid => $filename) {
      if (hosting_site_get_backup($bid)) {
        return drush_set_error('HOSTING_BACKUP_NOT_OF_SITE', dt('Backup @bid is not recorded as that file of this site: nothing was deleted.', array('@bid' => $bid)));
      }
      drush_log(dt('Backup @bid is not recorded any more: skipped.', array('@bid' => $bid)), 'notice');
      // An earlier task deleted it: with its file gone as well there is
      // nothing left to remove, and this task ends well.
      if (!file_exists($filename) && !is_link($filename)) {
        $own[$bid] = $filename;
      }
    }
    $task->args[1] = implode(',', $own);
  }

  if ($task->task_type == 'leftover_purge') {
    _hosting_site_pre_leftover_purge_task($task);
  }

}

/**
 * Populate the backend invocation for the leftover_purge task.
 *
 * The pseudo-site node has NO backend context (nothing was ever installed
 * under its name), so the invocation is re-targeted at its PLATFORM context:
 * $task->ref->hosting_name is what drush_hosting_task() reads as the invoke
 * alias. Args carry the leftover directory name; options carry the recorded
 * db name + host (the backend drops the db only on a fresh re-parse match)
 * and the db server context to drop it on.
 *
 * Authoritative frontend collision gate: when ANY live (non-deleted) site
 * record fleet-wide carries the recorded db name, the drop is withheld
 * entirely (directory-only purge). This covers the cross-platform shape the
 * single-platform backend sweep cannot see — e.g. a site migrated away whose
 * stranded artifact still names a db that a live site now legitimately owns
 * on another platform/server.
 */
function _hosting_site_pre_leftover_purge_task($task) {
  if ($task->ref->type != 'site') {
    drush_set_error('HOSTING_LEFTOVER_REF',
      dt('The leftover_purge task runs on leftover pseudo-site nodes only.'));
    return;
  }
  $info = hosting_site_leftover_info($task->ref->nid);
  if (empty($info['leftover']) || empty($info['platform'])
    || !hosting_leftover_name_is_manageable($info['leftover'])) {
    drush_set_error('HOSTING_LEFTOVER_META',
      dt('This site node carries no leftover pseudo-site record; refusing to purge.'));
    return;
  }
  $platform = node_load($info['platform']);
  if (!is_object($platform) || empty($platform->hosting_name)
    || (isset($platform->platform_status) && $platform->platform_status == HOSTING_PLATFORM_DELETED)) {
    drush_set_error('HOSTING_LEFTOVER_PLATFORM',
      dt('The platform holding this leftover could not be loaded (deleted?).'));
    return;
  }
  // Re-target the backend invocation at the platform context.
  $task->ref->hosting_name = $platform->hosting_name;
  $task->args = array($info['leftover']);
  if (!empty($info['db_name'])) {
    // Fleet-wide authoritative check: a live site record owning this db name
    // anywhere means it is NOT an orphan — withhold the drop.
    $holder = db_query("SELECT n.title FROM {hosting_site} h INNER JOIN {node} n ON n.nid = h.nid
      WHERE h.db_name = :db AND h.status <> :deleted AND h.nid <> :self",
      array(':db' => $info['db_name'], ':deleted' => HOSTING_SITE_DELETED, ':self' => $task->ref->nid))->fetchField();
    if ($holder) {
      drush_log(dt('Database @db is recorded for live site @site — not an orphan; the purge will remove the directory only.',
        array('@db' => $info['db_name'], '@site' => $holder)), 'warning');
    }
    else {
      $task->options['leftover_db_name'] = $info['db_name'];
      if (!empty($info['db_host'])) {
        $task->options['leftover_db_host'] = $info['db_host'];
      }
      $db_server = hosting_context_name($task->ref->db_server);
      if (is_string($db_server) && $db_server !== '') {
        $task->options['leftover_db_server'] = ltrim($db_server, '@');
      }
    }
  }
}


/**
 * implementation of the hosting_post_install hook
 */
function hosting_site_post_hosting_install_task($task, $data) {
  if ($task->ref->type == 'site') {
    $context = $data['context'];
    $packages = $context['packages'];
    hosting_package_sync($packages);
    hosting_package_instance_sync($task->ref->nid, $task->ref->type, $packages);
    $task->ref->site_status = HOSTING_SITE_ENABLED;
    $task->ref->no_verify = TRUE;
    $task->ref->verified = REQUEST_TIME;
    if (isset($data['self']['db_name'])) {
      $task->ref->db_name = $data['self']['db_name'];
    }
    if (!empty($context['cron_key'])) {
      $task->ref->cron_key = $context['cron_key'];
    }
    hosting_task_ref_save($task);

    if ($context['login_link']) {
      if (!empty($context['grav_admin_password'])) {
        drush_log(dt('New admin password made; the site page shows it once, for 24 hours, to users allowed to reset the password.'));
      }
      else {
        drush_log(dt('One-time login link generated; the site page offers it for 24 hours to users allowed to reset the password.'));
      }
      _hosting_site_cache_login_link($task->ref->nid, $context);
    }
  }
}

/**
 * Keep a task's login link for the site page, for 24 hours.
 *
 * A Grav site has no one-time link: its install and Reset login make a new
 * admin password instead, so the password is kept with the link and the site
 * page shows it once (hosting_site_goto()). It never reaches the task log or
 * the site's record, and it is kept in the panel's own database, never in the
 * shared cache (hosting_site_login_store()).
 */
function _hosting_site_cache_login_link($nid, $context) {
  // The timestamp is kept too: a cache expiry only says when the entry may be
  // deleted, not that it will be.
  $cache = array(
    'expire' => strtotime("+24 hours"),
    'link' => $context['login_link'],
  );
  if (!empty($context['grav_admin_password'])) {
    $cache['username'] = isset($context['grav_admin_username']) ? $context['grav_admin_username'] : '';
    $cache['password'] = $context['grav_admin_password'];
  }
  $cid = 'hosting:site:' . $nid . ':login_link';
  // A link an older panel kept in the shared cache for this site. Cleared
  // first: where the configured cache is this table, a clear after the write
  // would delete the new entry.
  cache_clear_all($cid, 'cache');
  hosting_site_login_store()->set($cid, $cache, $cache['expire']);
  hosting_site_login_store_prune('hosting:site:');
}

/**
 * Implements the hosting_failed_install hook
 */
function hosting_site_hosting_install_task_rollback($task, $data) {
  // @TODO : we need to check the returned list of errors, not the code.
  if (drush_cmp_error('PROVISION_DRUPAL_SITE_INSTALLED')) {
    // Site has already been installed. Try to import instead.
    drush_log(dt("This site appears to be installed already. Generating an import task."));
    hosting_add_task($task->rid, 'import');
  }
  else {
    $task->ref->no_verify = TRUE;
    $task->ref->site_status = HOSTING_SITE_DISABLED;
    hosting_task_ref_save($task);
  }
}

/**
 * Implements hook_hosting_post_disable().
 */
function hosting_site_post_hosting_disable_task($task, $data) {
  if (!empty($data['context']['backup_file']) && $data->ref->type == 'site') {
    $platform = node_load($task->ref->platform);
    hosting_site_add_backup($task->ref->nid, $platform->web_server, $data['context']['backup_file'], t('Generated before being disabled'), $data['context']['backup_file_size']);
  }
  $task->ref->site_status = HOSTING_SITE_DISABLED;
  $task->ref->no_verify = TRUE;
  hosting_task_ref_save($task);

  // Record the backup created during disable.
  $task->task_args['description'] = t('Pre-disable backup');
  hosting_site_post_hosting_backup_task($task, $data);
}

/**
 * Implements hook_hosting_post_restore().
 */
function hosting_site_post_hosting_restore_task($task, $data) {
  if (!empty($data['context']['backup_file']) && $task->ref->type == 'site') {
    $platform = node_load($task->ref->platform);
    // The pre-restore safety copy is forced to the restorable mode by the
    // backend; record the mode it publishes so the row stops rendering as an
    // unlabelled archive of unknown completeness.
    hosting_site_add_backup($task->ref->nid, $platform->web_server, $data['context']['backup_file'], t('Generated before being restored to a previous version'), $data['context']['backup_file_size'], hosting_site_backup_mode_from_context($data));
  }
  // The restored site runs on the database its deploy made; record it now,
  // as the Verify post-task would, not at the next Verify.
  if ($task->ref->type == 'site' && !empty($data['self']['db_name'])
    && $data['self']['db_name'] !== $task->ref->db_name) {
    $task->ref->db_name = $data['self']['db_name'];
    $task->ref->no_verify = TRUE;
    hosting_task_ref_save($task);
  }
  drush_set_context('HOSTING_SITE_RESTORE_RECORDED', TRUE);
}

/**
 * Implements hook_hosting_TASK_TYPE_task_rollback() for restore.
 *
 * A Restore whose deploy failed after the restored copy had replaced the
 * site keeps that copy, and the backend says so (restore_kept_replaced): the
 * safety copy taken before the Restore is listed and the copy's database
 * recorded, as after a successful Restore. The task stays failed.
 */
function hosting_site_hosting_restore_task_rollback($task, $data) {
  // A backend Restore that succeeded carries the flag too: when the post
  // task above recorded it before a later step of the front end failed, it
  // is not recorded twice; when the front end failed before its post phase,
  // it is recorded here.
  if ($task->ref->type != 'site' || !is_array($data) || !isset($data['context'])
    || !is_array($data['context']) || empty($data['context']['restore_kept_replaced'])
    || drush_get_context('HOSTING_SITE_RESTORE_RECORDED', FALSE)) {
    return;
  }
  drush_log(dt('The restored copy replaced the site before the Restore failed: its safety copy is listed and its database recorded.'), 'warning');
  hosting_site_post_hosting_restore_task($task, $data);
}

/**
 * Implements hook_hosting_post_enable().
 */
function hosting_site_post_hosting_enable_task($task, $data) {
  $task->ref->site_status = HOSTING_SITE_ENABLED;
  $task->ref->no_verify = TRUE;
  hosting_task_ref_save($task);
}

/**
 * Implements hook_hosting_post_DELETE().
 */
function hosting_site_post_hosting_delete_task($task, $data) {
  if ($task->ref->type == 'site') {
    $task->ref->site_status = HOSTING_SITE_DELETED;
    $task->ref->no_verify = TRUE;
    hosting_task_ref_save($task);
    hosting_context_delete($task->ref->nid);

    // Nothing queued for this site may run against its gone context.
    $cancelled = hosting_task_cancel_queued($task->ref->nid, 'the site was deleted', $task->nid);
    if ($cancelled) {
      drush_log(dt('Cancelled @n queued task(s) of the deleted site.', array('@n' => $cancelled)), 'ok');
    }

    // Record the backup created during delete.
    $task->task_args['description'] = t('Pre-delete backup');
    hosting_site_post_hosting_backup_task($task, $data);

    // Clean up package instances
    hosting_package_instance_sync($task->ref->nid, 'site');
  }
}

/**
 * Implements hook_post_hosting_TASK_TYPE_task().
 *
 * Retires the pseudo-site after a successful leftover purge,
 * mirroring the standard site delete post-task, and drops the leftover from
 * the platform's recorded list immediately (the next verify would too, but
 * the button should go now).
 */
function hosting_site_post_hosting_leftover_purge_task($task, $data) {
  if (!isset($task->ref) || $task->ref->type != 'site') {
    return;
  }
  $nid = $task->ref->nid;
  if (!hosting_site_is_leftover($nid)) {
    return;
  }
  $info = hosting_site_leftover_info($nid);

  $task->ref->site_status = HOSTING_SITE_DELETED;
  $task->ref->no_verify = TRUE;
  hosting_task_ref_save($task);
  hosting_context_delete($nid);
  variable_del('hosting_leftover_site_' . $nid);

  if (!empty($info['platform']) && !empty($info['leftover'])) {
    $leftover_var = 'hosting_leftover_platform_' . $info['platform'];
    $list = variable_get($leftover_var, array());
    if (is_array($list) && isset($list[$info['leftover']])) {
      unset($list[$info['leftover']]);
      if (count($list)) {
        variable_set($leftover_var, $list);
      }
      else {
        variable_del($leftover_var);
      }
    }
  }
}

/**
 * Implements hook_hosting_post_backup().
 *
 * Adds the data file that was saved to the site backup history.
 * This is needed to be able to restore.
 */
function hosting_site_post_hosting_backup_task($task, $data) {
  if (!empty($data['context']['backup_file']) && $task->ref->type == 'site') {
    $platform = node_load($task->ref->platform);

    $desc = isset($task->task_args['description']) ? $task->task_args['description'] : '';
    $desc = ($desc) ? $desc : t('Generated on request');
    $backup_mode = hosting_site_backup_mode_from_context($data);
    hosting_site_add_backup($task->ref->nid, $platform->web_server, $data['context']['backup_file'], $desc, $data['context']['backup_file_size'], $backup_mode);
  }
}


/**
 * What a person has changed on a site that is being imported, of the fields an
 * Import writes and the site's form has.
 *
 * Changed since the Import began, or before it while it waited: the Verify of
 * that save waited as well (ref_edited), and what the site had got by then is
 * newer than what the backend knows. The default client is what a site found
 * on the server has before its Import, and nobody's choice.
 */
function hosting_site_edited_since($task) {
  $edited = array();
  $now = node_load($task->rid, NULL, TRUE);
  if (empty($task->ref_begun) || !is_object($now)) {
    return $edited;
  }
  foreach (array('client', 'aliases', 'redirection', 'http_basic_auth_username', 'http_basic_auth_password', 'http_basic_auth_message', 'http_basic_auth_whitelist') as $name) {
    $old = isset($task->ref_begun->$name) ? $task->ref_begun->$name : NULL;
    $new = isset($now->$name) ? $now->$name : NULL;
    // As text: "0123" is another password than "123".
    $same = (is_array($old) || is_array($new)) ? array_values((array) $old) === array_values((array) $new) : (string) $old === (string) $new;
    $given = !empty($task->ref_edited) && !empty($new) && ($name != 'client' || $new != hosting_get_default_client());
    if (!$same || $given) {
      $edited[$name] = $new;
    }
  }
  return $edited;
}

/**
 * Implements hook_post_hosting_import_task().
 */
function hosting_site_post_hosting_import_task($task, $data) {
  // The import takes the client, the aliases and the password of the site from
  // the backend, which knows nothing of an edit saved since the task began.
  $transaction = hosting_task_node_lock($task->rid);
  $edited = hosting_site_edited_since($task);
  $site_nid = hosting_drush_import($task->ref->hosting_name);

  // Update the site node with the database name.
  $node = node_load($site_nid, NULL, TRUE);
  hosting_task_ref_lay($task, $node);
  if (isset($data['self']['db_name'])) {
    $node->db_name = $data['self']['db_name'];
  }
  if (isset($edited['aliases'])) {
    // Beside the names found on the server, less those taken away.
    $gone = array_diff((array) $task->ref_begun->aliases, (array) $edited['aliases']);
    $found = !empty($node->aliases) && is_array($node->aliases) ? array_diff($node->aliases, $gone) : array();
    $edited['aliases'] = array_values(array_unique(array_merge($found, (array) $edited['aliases'])));
  }
  foreach ($edited as $name => $value) {
    $node->$name = $value;
  }
  node_save($node);
  hosting_task_node_stamp($node);
  unset($transaction);

  $packages = $data['context']['packages'];
  hosting_package_sync($packages);
  hosting_package_instance_sync($task->ref->nid, $task->ref->type, $packages);
}

/**
 * Implements hook_post_hosting_verify_task().
 */
function hosting_site_post_hosting_verify_task($task, $data) {
  if ($task->ref->type == 'site') {
    $task->ref->verified = REQUEST_TIME;
    $task->ref->no_verify = TRUE;
    if (isset($data['self']['db_name'])) {
      $task->ref->db_name = $data['self']['db_name'];
    }
    if (!empty($data['context']['cron_key'])) {
      $task->ref->cron_key = $data['context']['cron_key'];
    }
    hosting_task_ref_save($task);

    $context = $data['context'];
    $packages = $context['packages'];
    hosting_package_sync($packages);
    hosting_package_instance_sync($task->ref->nid, $task->ref->type, $packages);
  }
}

/**
 * Implements the hosting_failed_install hook
 */
function hosting_site_hosting_verify_task_rollback($task, $data) {
  if ($task->ref->type == 'site') {
    $task->ref->no_verify = TRUE;
    $task->ref->verified = 0;
    hosting_task_ref_save($task);
  }
}

/**
 * Implements hook_hosting_import_task_rollback().
 */
function hosting_site_hosting_import_task_rollback($task, $data) {
  if ($task->ref->type == 'site') {
    $task->ref->no_verify = TRUE;
    $task->ref->verified = 0;
    $task->ref->site_status = HOSTING_SITE_DISABLED;
    hosting_task_ref_save($task);
  }
}

/**
 * Implements hook_post_hosting_login_reset_task().
 */
function hosting_site_post_hosting_login_reset_task($task, $data) {
  if ($task->ref->type == 'site') {
    $task->ref->no_verify = TRUE;
    hosting_task_ref_save($task);

    $context = $data['context'];
    if ($context['login_link']) {
      _hosting_site_cache_login_link($task->ref->nid, $context);
    }
  }
}

/**
 * Implements the hosting_post_backup_delete hook
 */
function hosting_site_post_hosting_backup_delete_task($task, $data) {
  if ($task->ref->type == 'site') {
    foreach (array_keys(hosting_site_own_backups($task->rid, $task->task_args)) as $bid) {
      hosting_site_delete_backup($bid);
    }
  }
}
